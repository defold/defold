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

#ifndef DMGRAPHICS_OPENGL_DEFINES_H
#define DMGRAPHICS_OPENGL_DEFINES_H

#if defined(__linux__) && !defined(ANDROID)

#if defined(DM_GRAPHICS_USE_OPENGLES)
#define GL_GLEXT_PROTOTYPES
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#define GL_BGRA GL_BGRA_EXT
#else
#define GL_HAS_RENDERDOC_SUPPORT
#include <GL/gl.h>
#endif

#elif defined (__MACH__)

#if defined(DM_PLATFORM_IOS)
#include <OpenGLES/ES2/gl.h>
#include <OpenGLES/ES2/glext.h>
#else
#include <OpenGL/gl3.h>
#include <OpenGL/gl3ext.h>
#endif

#elif defined (_WIN32)

#define GL_HAS_RENDERDOC_SUPPORT
#include <dlib/safe_windows.h>
#include <stdlib.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include <win32/glut.h>

#include "win32/glext.h"
#include "win32/glcorearb.h"

#elif defined (ANDROID)
#define GL_GLEXT_PROTOTYPES
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#define GL_BGRA GL_BGRA_EXT
#ifndef GL_SHADER_STORAGE_BUFFER
// Android uses GLES2 headers, but loads GLES 3.1 entry points at runtime.
// These enums must be available when compiling the runtime-gated SSBO path.
#define GL_SHADER_STORAGE_BUFFER              0x90D2
#endif
#ifndef GL_MAX_SHADER_STORAGE_BLOCK_SIZE
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE      0x90DE
#endif
#ifndef GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS 0x90DD
#endif
#ifndef GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS
#define GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS  0x90DB
#endif
#ifndef GL_DRAW_INDIRECT_BUFFER
#define GL_DRAW_INDIRECT_BUFFER               0x8F3F
#endif
#ifndef GL_COMMAND_BARRIER_BIT
#define GL_COMMAND_BARRIER_BIT                0x00000040
#endif
#ifndef GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT
#define GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT    0x00000001
#endif
#elif defined (__EMSCRIPTEN__)
#include <GL/gl.h>
#include <GL/glext.h>
#else
#error "Platform not supported."
#endif

#ifdef __ANDROID__
    #define DMGRAPHICS_TEX_IMAGE_3D                PFN_glTexImage3D
    #define DMGRAPHICS_TEX_SUB_IMAGE_3D            PFN_glTexSubImage3D
    #define DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D     PFN_glCompressedTexImage3D
    #define DMGRAPHICS_COMPRESSED_TEX_SUB_IMAGE_3D PFN_glCompressedTexSubImage3D
#else
    #define DMGRAPHICS_TEX_IMAGE_3D                glTexImage3D
    #define DMGRAPHICS_TEX_SUB_IMAGE_3D            glTexSubImage3D
    #define DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D     glCompressedTexImage3D
    #define DMGRAPHICS_COMPRESSED_TEX_SUB_IMAGE_3D glCompressedTexSubImage3D
#endif

// Types
#define DMGRAPHICS_TYPE_UNSIGNED_SHORT_4444                 (GL_UNSIGNED_SHORT_4_4_4_4)
#define DMGRAPHICS_TYPE_UNSIGNED_SHORT_565                  (GL_UNSIGNED_SHORT_5_6_5)


#ifdef GL_HALF_FLOAT
#define DMGRAPHICS_TYPE_HALF_FLOAT                          (GL_HALF_FLOAT)
#else
#define DMGRAPHICS_TYPE_HALF_FLOAT                          (0x140B)
#endif

#ifdef GL_HALF_FLOAT_OES
#define DMGRAPHICS_TYPE_HALF_FLOAT_OES                      (GL_HALF_FLOAT_OES)
#else
#define DMGRAPHICS_TYPE_HALF_FLOAT_OES                      (0x8D61)
#endif

// Texture arrays
#ifdef GL_SAMPLER_2D_ARRAY
#define DMGRAPHICS_SAMPLER_2D_ARRAY                         (GL_SAMPLER_2D_ARRAY)
#else
#define DMGRAPHICS_SAMPLER_2D_ARRAY                         (0x8DC1)
#endif

#ifdef GL_UNSIGNED_INT_SAMPLER_2D
#define DMGRAPHICS_UNSIGNED_INT_SAMPLER_2D                  (GL_UNSIGNED_INT_SAMPLER_2D)
#else
#define DMGRAPHICS_UNSIGNED_INT_SAMPLER_2D                  (0x8DD2)
#endif

#ifdef GL_R32UI
#define DMGRAPHICS_TEXTURE_FORMAT_R32UI                     (GL_R32UI)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_R32UI                     (0x8236)
#endif

#ifdef GL_RED_INTEGER
#define DMGRAPHICS_TEXTURE_FORMAT_RED_INTEGER               (GL_RED_INTEGER)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RED_INTEGER               (0x8D94)
#endif

// Texture images
#ifdef GL_IMAGE_2D
    #define DMGRAPHICS_IMAGE_2D                         (GL_IMAGE_2D)
#else
    #define DMGRAPHICS_IMAGE_2D                         (0x904D)
#endif

// 3D Texturing
#ifdef GL_SAMPLER_3D
    #define DMGRAPHICS_SAMPLER_3D (GL_SAMPLER_3D)
#else
    #define DMGRAPHICS_SAMPLER_3D (0x8B5F)
#endif

#ifdef GL_IMAGE_3D
    #define DMGRAPHICS_IMAGE_3D (GL_IMAGE_3D)
#else
    #define DMGRAPHICS_IMAGE_3D (0x904E)
#endif

#ifdef GL_TEXTURE_WRAP_R
    #define DMGRAPHICS_TEXTURE_WRAP_R (GL_TEXTURE_WRAP_R)
#else
    #define DMGRAPHICS_TEXTURE_WRAP_R (0x8072)
#endif

// Barrier bits
#ifdef GL_SHADER_IMAGE_ACCESS_BARRIER_BIT
    #define DMGRAPHICS_BARRIER_BIT_SHADER_IMAGE_ACCESS       (GL_SHADER_IMAGE_ACCESS_BARRIER_BIT)
#else
    #define DMGRAPHICS_BARRIER_BIT_SHADER_IMAGE_ACCESS       (0x00000020)
#endif

#ifdef GL_TEXTURE_FETCH_BARRIER_BIT
    #define DMGRAPHICS_BARRIER_BIT_TEXTURE_FETCH              (GL_TEXTURE_FETCH_BARRIER_BIT)
#else
    #define DMGRAPHICS_BARRIER_BIT_TEXTURE_FETCH              (0x00000008)
#endif

#ifdef GL_SHADER_STORAGE_BARRIER_BIT
    #define DMGRAPHICS_BARRIER_BIT_SHADER_STORAGE             (GL_SHADER_STORAGE_BARRIER_BIT)
#else
    #define DMGRAPHICS_BARRIER_BIT_SHADER_STORAGE             (0x00002000)
#endif

#define DMGRAPHICS_BARRIER_BIT_BUFFER_UPDATE (0x00000200)

// GL_READ_WRITE
#ifdef GL_READ_WRITE
    #define DMGRAPHICS_READ_WRITE               (GL_READ_WRITE)
#else
    #define DMGRAPHICS_READ_WRITE               (0x88BA)
#endif

// GL_READ_ONLY
#ifdef GL_READ_ONLY
    #define DMGRAPHICS_READ_ONLY                (GL_READ_ONLY)
#else
    #define DMGRAPHICS_READ_ONLY                (0x88B8)
#endif

// GL_MAJOR_VERSION
#ifdef GL_MAJOR_VERSION
    #define DMGRAPHICS_MAJOR_VERSION           (GL_MAJOR_VERSION)
#else
    #define DMGRAPHICS_MAJOR_VERSION           (0x821B)
#endif

// GL_MINOR_VERSION
#ifdef GL_MINOR_VERSION
    #define DMGRAPHICS_MINOR_VERSION           (GL_MINOR_VERSION)
#else
    #define DMGRAPHICS_MINOR_VERSION           (0x821C)
#endif

#ifdef GL_DEPTH_STENCIL_OES
#define DMGRAPHICS_FORMAT_DEPTH_STENCIL (GL_DEPTH_STENCIL_OES)
#else
#define DMGRAPHICS_FORMAT_DEPTH_STENCIL (GL_DEPTH_STENCIL)
#endif

#ifdef GL_UNSIGNED_INT_24_8_OES
#define DMGRAPHICS_TYPE_UNSIGNED_INT_24_8 (GL_UNSIGNED_INT_24_8_OES)
#else
#define DMGRAPHICS_TYPE_UNSIGNED_INT_24_8 (GL_UNSIGNED_INT_24_8)
#endif

// Render buffer storage formats
#ifdef GL_DEPTH_STENCIL_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH_STENCIL       (GL_DEPTH24_STENCIL8_OES)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH_STENCIL       (GL_DEPTH_STENCIL)
#endif

#ifdef GL_DEPTH_COMPONENT24_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24             (GL_DEPTH_COMPONENT24_OES)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24             (GL_DEPTH_COMPONENT)
#endif

#ifdef GL_DEPTH_COMPONENT16_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH16             (GL_DEPTH_COMPONENT16_OES)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH16             (GL_DEPTH_COMPONENT16)
#endif

#ifdef GL_STENCIL_INDEX8_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL8            (GL_STENCIL_INDEX8_OES)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL8            (GL_STENCIL_INDEX8)
#endif

#ifdef GL_DEPTH24_STENCIL8_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24_STENCIL8    (GL_DEPTH24_STENCIL8_OES)
#elif defined(GL_DEPTH24_STENCIL8)
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24_STENCIL8    (GL_DEPTH24_STENCIL8)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24_STENCIL8    (0x88F0)
#endif

#ifdef GL_STENCIL_INDEX_OES
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL             (GL_STENCIL_INDEX_OES)
#elif defined(GL_STENCIL_INDEX)
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL             (GL_STENCIL_INDEX)
#else
#define DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL             (0x1901)
#endif
#ifdef GL_COLOR_EXT
#define DMGRAPHICS_RENDER_BUFFER_COLOR                      (GL_COLOR_EXT)
#else
#define DMGRAPHICS_RENDER_BUFFER_COLOR                      (0x1800)
#endif
#ifdef GL_DEPTH_EXT
#define DMGRAPHICS_RENDER_BUFFER_DEPTH                      (GL_DEPTH_EXT)
#else
#define DMGRAPHICS_RENDER_BUFFER_DEPTH                      (0x1801)
#endif
#ifdef GL_STENCIL_EXT
#define DMGRAPHICS_RENDER_BUFFER_STENCIL                    (GL_STENCIL_EXT)
#else
#define DMGRAPHICS_RENDER_BUFFER_STENCIL                    (0x1802)
#endif
#define DMGRAPHICS_RENDER_BUFFER_COLOR_ATTACHMENT           (GL_COLOR_ATTACHMENT0)
#define DMGRAPHICS_RENDER_BUFFER_DEPTH_ATTACHMENT           (GL_DEPTH_ATTACHMENT)
#define DMGRAPHICS_RENDER_BUFFER_STENCIL_ATTACHMENT         (GL_STENCIL_ATTACHMENT)

// Texture formats
// Some platforms (e.g Android) supports texture formats even when undefined
// We check this at runtime through extensions supported
#if defined(GL_RED) && !defined (__EMSCRIPTEN__)
#define DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE                 (GL_RED)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE                 (GL_LUMINANCE)
#endif

#if defined(GL_RG) && !defined (__EMSCRIPTEN__)
#define DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE_ALPHA           (GL_RG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE_ALPHA           (GL_LUMINANCE_ALPHA)
#endif
#define DMGRAPHICS_TEXTURE_FORMAT_RGB                       (GL_RGB)
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA                      (GL_RGBA)

// Texture formats related to floating point textures and render targets
// There is a bit of difference on format and internal format enums
// should be used for OGL ES 2.0, WebGL and desktop contexts, hence the
// ifdefs below.

// Default values (e.g. 0x8xxx ) from engine/graphics/src/opengl/win32/glext.h
// https://github.com/KhronosGroup/OpenGL-Registry/blob/master/api/GL/glext.h
// https://github.com/KhronosGroup/OpenGL-Registry/blob/master/api/GL/glext.h#L5000-L5027
#if defined(GL_RED_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RED                       (GL_RED_EXT)
#elif defined(GL_RED)
#define DMGRAPHICS_TEXTURE_FORMAT_RED                       (GL_RED)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RED                       (GL_LUMINANCE)
#endif

#if defined(GL_RG_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RG                        (GL_RG_EXT)
#elif defined(GL_RG)
#define DMGRAPHICS_TEXTURE_FORMAT_RG                        (GL_RG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RG                        (GL_LUMINANCE_ALPHA)
#endif

#if defined(GL_RGB32F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RGB32F                    (GL_RGB32F_EXT)
#elif defined(GL_RGB32F)
#define DMGRAPHICS_TEXTURE_FORMAT_RGB32F                    (GL_RGB32F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB32F                    (GL_RGB)
#endif

#if defined(GL_RGBA32F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA32F                   (GL_RGBA32F_EXT)
#elif defined(GL_RGBA32F)
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA32F                   (GL_RGBA32F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA32F                   (GL_RGBA)
#endif

#if defined(GL_RGB16F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RGB16F                    (GL_RGB16F_EXT)
#elif defined(GL_RGB16F)
#define DMGRAPHICS_TEXTURE_FORMAT_RGB16F                    (GL_RGB16F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB16F                    (GL_RGB)
#endif

#if defined(GL_RGBA16F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA16F                   (GL_RGBA16F_EXT)
#elif defined(GL_RGBA16F)
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA16F                   (GL_RGBA16F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA16F                   (GL_RGBA)
#endif

#if defined(GL_R16F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_R16F                      (GL_R16F_EXT)
#elif defined(GL_R16F)
#define DMGRAPHICS_TEXTURE_FORMAT_R16F                      (GL_R16F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_R16F                      (0x822D)
#endif

#if defined(GL_R32F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_R32F                      (GL_R32F_EXT)
#elif defined(GL_R32F)
#define DMGRAPHICS_TEXTURE_FORMAT_R32F                      (GL_R32F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_R32F                      (0x822E)
#endif

#if defined(GL_RG16F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RG16F                     (GL_RG16F_EXT)
#elif defined(GL_RG16F)
#define DMGRAPHICS_TEXTURE_FORMAT_RG16F                     (GL_RG16F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RG16F                     (0x822F)
#endif

#if defined(GL_RG32F_EXT)
#define DMGRAPHICS_TEXTURE_FORMAT_RG32F                     (GL_RG32F_EXT)
#elif defined(GL_RG32F)
#define DMGRAPHICS_TEXTURE_FORMAT_RG32F                     (GL_RG32F)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RG32F                     (0x8230)
#endif

// Compressed texture formats
#ifdef GL_COMPRESSED_RGB_S3TC_DXT1_EXT
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_DXT1                  (GL_COMPRESSED_RGB_S3TC_DXT1_EXT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_DXT1                  0x83F0
#endif
#ifdef GL_COMPRESSED_RGBA_S3TC_DXT1_EXT
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT1                 (GL_COMPRESSED_RGBA_S3TC_DXT1_EXT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT1                 0x83F1
#endif
#ifdef GL_COMPRESSED_RGBA_S3TC_DXT3_EXT
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT3                 (GL_COMPRESSED_RGBA_S3TC_DXT3_EXT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT3                 0x83F2
#endif
#ifdef GL_COMPRESSED_RGBA_S3TC_DXT5_EXT
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT5                 (GL_COMPRESSED_RGBA_S3TC_DXT5_EXT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT5                 0x83F3
#endif


#ifdef GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_2BPPV1          (GL_COMPRESSED_RGB_PVRTC_2BPPV1_IMG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_2BPPV1          0x8C01
#endif
#ifdef GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_4BPPV1          (GL_COMPRESSED_RGB_PVRTC_4BPPV1_IMG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_4BPPV1          0x8C00
#endif
#ifdef GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1         (GL_COMPRESSED_RGBA_PVRTC_2BPPV1_IMG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1         0x8C03
#endif
#ifdef GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1         (GL_COMPRESSED_RGBA_PVRTC_4BPPV1_IMG)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1         0x8C02
#endif
#ifdef ETC1_RGB8_OES
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_ETC1                  (ETC1_RGB8_OES)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_ETC1                  0x8D64
#endif

#ifdef GL_COMPRESSED_RED_RGTC1
#define DMGRAPHICS_TEXTURE_FORMAT_RED_RGTC1                 (GL_COMPRESSED_RED_RGTC1)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RED_RGTC1                 0x8DBB
#endif
#ifdef GL_COMPRESSED_SIGNED_RED_RGTC1
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RED_RGTC1          (GL_COMPRESSED_SIGNED_RED_RGTC1)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RED_RGTC1          0x8DBC
#endif
#ifdef GL_COMPRESSED_RG_RGTC2
#define DMGRAPHICS_TEXTURE_FORMAT_RG_RGTC2                  (GL_COMPRESSED_RG_RGTC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RG_RGTC2                  0x8DBD
#endif
#ifdef GL_COMPRESSED_SIGNED_RG_RGTC2
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RG_RGTC2           (GL_COMPRESSED_SIGNED_RG_RGTC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RG_RGTC2           0x8DBE
#endif

#ifdef GL_COMPRESSED_RGBA_BPTC_UNORM
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_BPTC_UNORM           (GL_COMPRESSED_RGBA_BPTC_UNORM)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_BPTC_UNORM           0x8E8C
#endif
#ifdef GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB_ALPHA_BPTC_UNORM     (GL_COMPRESSED_SRGB_ALPHA_BPTC_UNORM)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB_ALPHA_BPTC_UNORM     0x8E8D
#endif
#ifdef GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_BPTC_SIGNED_FLOAT     (GL_COMPRESSED_RGB_BPTC_SIGNED_FLOAT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_BPTC_SIGNED_FLOAT     0x8E8E
#endif
#ifdef GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_BPTC_UNSIGNED_FLOAT   (GL_COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB_BPTC_UNSIGNED_FLOAT   0x8E8F
#endif
#ifdef GL_COMPRESSED_RGB8_ETC2
#define DMGRAPHICS_TEXTURE_FORMAT_RGB8_ETC2                 (GL_COMPRESSED_RGB8_ETC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB8_ETC2                 0x9274
#endif
#ifdef GL_COMPRESSED_SRGB8_ETC2
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ETC2                (GL_COMPRESSED_SRGB8_ETC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ETC2                0x9275
#endif
#ifdef GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2
#define DMGRAPHICS_TEXTURE_FORMAT_RGB8_PUNCHTHROUGH_ALPHA1_ETC2     (GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGB8_PUNCHTHROUGH_ALPHA1_ETC2     0x9276
#endif
#ifdef GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2    (GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2    0x9277
#endif
#ifdef GL_COMPRESSED_RGBA8_ETC2_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA8_ETC2_EAC            (GL_COMPRESSED_RGBA8_ETC2_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA8_ETC2_EAC            0x9278
#endif
#ifdef GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ALPHA8_ETC2_EAC     (GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ALPHA8_ETC2_EAC     0x9279
#endif
#ifdef GL_COMPRESSED_R11_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_R11_EAC                   (GL_COMPRESSED_R11_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_R11_EAC                   0x9270
#endif
#ifdef GL_COMPRESSED_SIGNED_R11_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_R11_EAC            (GL_COMPRESSED_SIGNED_R11_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_R11_EAC            0x9271
#endif
#ifdef GL_COMPRESSED_RG11_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_RG11_EAC                  (GL_COMPRESSED_RG11_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RG11_EAC                  0x9272
#endif
#ifdef GL_COMPRESSED_SIGNED_RG11_EAC
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RG11_EAC           (GL_COMPRESSED_SIGNED_RG11_EAC)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SIGNED_RG11_EAC           0x9273
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_4x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR         (GL_COMPRESSED_RGBA_ASTC_4x4_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR         0x93B0
#endif

#ifdef GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ALPHA8_ASTC_4x4_KHR (GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_SRGB8_ALPHA8_ASTC_4x4_KHR 0x93D0
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x4_KHR         (GL_COMPRESSED_RGBA_ASTC_5x4_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x4_KHR         0x93B1
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x5_KHR         (GL_COMPRESSED_RGBA_ASTC_5x5_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x5_KHR         0x93B2
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x5_KHR         (GL_COMPRESSED_RGBA_ASTC_6x5_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x5_KHR         0x93B3
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x6_KHR         (GL_COMPRESSED_RGBA_ASTC_6x6_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x6_KHR         0x93B4
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x5_KHR         (GL_COMPRESSED_RGBA_ASTC_8x5_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x5_KHR         0x93B5
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x6_KHR         (GL_COMPRESSED_RGBA_ASTC_8x6_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x6_KHR         0x93B6
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x8_KHR         (GL_COMPRESSED_RGBA_ASTC_8x8_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x8_KHR         0x93B7
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x5_KHR         (GL_COMPRESSED_RGBA_ASTC_10x5_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x5_KHR         0x93B8
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x6_KHR         (GL_COMPRESSED_RGBA_ASTC_10x6_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x6_KHR         0x93B9
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x8_KHR         (GL_COMPRESSED_RGBA_ASTC_10x8_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x8_KHR         0x93BA
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x10_KHR         (GL_COMPRESSED_RGBA_ASTC_10x10_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x10_KHR         0x93BB
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x10_KHR         (GL_COMPRESSED_RGBA_ASTC_12x10_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x10_KHR         0x93BC
#endif

#ifdef GL_COMPRESSED_RGBA_ASTC_5x4_KHR
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x12_KHR         (GL_COMPRESSED_RGBA_ASTC_12x12_KHR)
#else
#define DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x12_KHR         0x93BD
#endif

#ifdef GL_COMPUTE_SHADER
#define DMGRAPHICS_TYPE_COMPUTE_SHADER                      (GL_COMPUTE_SHADER)
#else
#define DMGRAPHICS_TYPE_COMPUTE_SHADER                      (0x91B9)
#endif

#ifndef GL_UNIFORM_BUFFER
#define GL_UNIFORM_BUFFER                                0x8A11
#endif

#ifndef GL_INVALID_INDEX
#define GL_INVALID_INDEX                                 0xFFFFFFFFu
#endif

#ifndef GL_UNIFORM_BLOCK_BINDING
#define GL_UNIFORM_BLOCK_BINDING                         0x8A3F
#endif

#ifndef GL_UNIFORM_OFFSET
#define GL_UNIFORM_OFFSET                                0x8A3B
#endif

#ifndef GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES
#define GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES          0x8A43
#endif

#ifndef GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS
#define GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS                 0x8A42
#endif

#ifndef GL_UNIFORM_BLOCK_DATA_SIZE
#define GL_UNIFORM_BLOCK_DATA_SIZE                       0x8A40
#endif

#ifndef GL_UNIFORM_BLOCK_INDEX
#define GL_UNIFORM_BLOCK_INDEX                           0x8A3A
#endif

// GLES 2 headers omit the mip range and layered binding queries used on GLES 3.
#ifndef GL_TEXTURE_BASE_LEVEL
#define GL_TEXTURE_BASE_LEVEL                            0x813C
#endif
#ifndef GL_TEXTURE_MAX_LEVEL
#define GL_TEXTURE_MAX_LEVEL                             0x813D
#endif
#ifndef GL_TEXTURE_BINDING_3D
#define GL_TEXTURE_BINDING_3D                            0x806A
#endif
#ifndef GL_TEXTURE_BINDING_2D_ARRAY
#define GL_TEXTURE_BINDING_2D_ARRAY                      0x8C1D
#endif

// GLES 2 headers omit these pixel pack enums. Use them only on desktop GL and GLES 3.
#ifndef GL_PACK_ROW_LENGTH
#define GL_PACK_ROW_LENGTH                               0x0D02
#endif
#ifndef GL_PACK_SKIP_ROWS
#define GL_PACK_SKIP_ROWS                                0x0D03
#endif
#ifndef GL_PACK_SKIP_PIXELS
#define GL_PACK_SKIP_PIXELS                              0x0D04
#endif
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER                             0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING                     0x88ED
#endif

// Optional native pixel-store settings can reverse the order of the packed rows.
#ifndef GL_PACK_INVERT_MESA
#define GL_PACK_INVERT_MESA                              0x8758
#endif
#ifndef GL_PACK_REVERSE_ROW_ORDER_ANGLE
#define GL_PACK_REVERSE_ROW_ORDER_ANGLE                  0x93A4
#endif

#ifndef GL_RGBA_INTEGER
#define GL_RGBA_INTEGER                                  0x8D99
#endif
#ifndef GL_IMPLEMENTATION_COLOR_READ_FORMAT
#define GL_IMPLEMENTATION_COLOR_READ_FORMAT              0x8B9B
#endif
#ifndef GL_IMPLEMENTATION_COLOR_READ_TYPE
#define GL_IMPLEMENTATION_COLOR_READ_TYPE                0x8B9A
#endif

#ifndef GL_READ_BUFFER
#define GL_READ_BUFFER                                   0x0C02
#endif

#ifndef GL_DRAW_BUFFER0
#define GL_DRAW_BUFFER0                                  0x8825
#endif

#ifndef GL_READ_FRAMEBUFFER_BINDING
#define GL_READ_FRAMEBUFFER_BINDING                      0x8CAA
#endif
#ifndef GL_FRAMEBUFFER_BINDING
#define GL_FRAMEBUFFER_BINDING                           0x8CA6
#endif
#ifndef GL_READ_FRAMEBUFFER
#define GL_READ_FRAMEBUFFER                              0x8CA8
#endif

#ifndef GL_DRAW_FRAMEBUFFER
#define GL_DRAW_FRAMEBUFFER                              0x8CA9
#endif

#ifndef GL_MAX_SAMPLES
#define GL_MAX_SAMPLES                                   0x8D57
#endif

#ifndef GL_R8
#define GL_R8                                            0x8229
#endif

#ifndef GL_RG8
#define GL_RG8                                           0x822B
#endif

#ifndef GL_RGB8
#define GL_RGB8                                          0x8051
#endif

#ifndef GL_RGBA8
#define GL_RGBA8                                         0x8058
#endif

#ifndef GL_RGB565
#define GL_RGB565                                        0x8D62
#endif

#ifndef GL_RGBA4
#define GL_RGBA4                                         0x8056
#endif

#endif // DMGRAPHICS_OPENGL_DEFINES_H
