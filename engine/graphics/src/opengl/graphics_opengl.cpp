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

#include <string.h>
#include <stdio.h>
#include <assert.h>
#include <dlib/dlib.h>
#include <dlib/log.h>
#include <dlib/profile.h>
#include <dlib/hash.h>
#include <dlib/align.h>
#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/thread.h>
#include <dlib/jobsystem.h>
#include <dlib/time.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/dlib/dstrings.h>

#ifdef __EMSCRIPTEN__
    #include <emscripten/emscripten.h>
    #include <emscripten/html5.h>

// Removes the object of a lost context from the tables of Emscripten. glDelete* can't do it after the
// restore, as deleting an object of the lost context is an error on the restored one. Names are unique
// across the tables.
EM_JS(void, dmGraphicsForgetGLObject, (int name), {
    var tables = [GL.buffers, GL.framebuffers, GL.programs, GL.renderbuffers, GL.shaders, GL.textures, GL.vaos];
    for (var i = 0; i < tables.length; ++i) {
        var object = tables[i][name];
        if (object) {
            object.name = 0;
            tables[i][name] = null;
            return;
        }
    }
});
#endif

#include <platform/platform_window_opengl.h>

#include "graphics_opengl_defines.h"
#include "../graphics_private.h"
#include "../graphics_native.h"
#include "../graphics_adapter.h"
#include "graphics_opengl_private.h"
#include <platform/window.hpp>

#if defined(__APPLE_CC__)
    #if defined(DM_PLATFORM_IOS)
        #include <platform/platform_window_ios.h>
        #include <OpenGLES/ES3/gl.h>
    #else
        #include <OpenGL/gl3.h>
        #include <OpenGL/gl.h> // Legacy OpenGL entry points and ARB extensions.
    #endif
#elif defined(ANDROID)
    #include <platform/platform_window_android.h>
    #include <EGL/egl.h>
    #include <GLES/gl.h>
#else
    #include <GL/gl.h>
#endif

#if defined (ANDROID)
    #define GL_GLEXT_PROTOTYPES
    #include <GLES2/gl2ext.h>

    #define glDrawArraysInstanced PFN_glDrawArraysInstanced
    #define glDrawElementsInstanced PFN_glDrawElementsInstanced
    #define glVertexAttribDivisor PFN_glVertexAttribDivisor

#elif defined (__MACH__)
    // NOP
#elif defined (__linux__)
    // NOP
#elif defined (_WIN32)
    #ifdef GL_GLEXT_PROTOTYPES
        #undef GL_GLEXT_PROTOTYPES
        #include "win32/glext.h"
        #define GL_GLEXT_PROTOTYPES
    #else
        #include "win32/glext.h"
    #endif

    // VBO Extension for OGL 1.4.1
    typedef void (APIENTRY * PFNGLGENPROGRAMARBPROC) (GLenum, GLuint *);
    typedef void (APIENTRY * PFNGLVERTEXPARAMFLOAT4ARBPROC) (GLenum, GLuint, GLfloat, GLfloat, GLfloat, GLfloat);
    typedef void (APIENTRY * PFNGLVERTEXATTRIBSETPROC) (GLuint);
    typedef void (APIENTRY * PFNGLVERTEXATTRIBPTRPROC) (GLuint, GLint, GLenum, GLboolean, GLsizei, const GLvoid *);
    typedef void (APIENTRY * PFNGLTEXPARAM2DPROC) (GLenum, GLint, GLenum, GLsizei, GLsizei, GLint, GLsizei, const GLvoid *);
    typedef void (APIENTRY * PFNGLCOMPRTEXSUB2DPROC) (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLsizei, const GLvoid *);
    typedef void (APIENTRY * PFNGLBINDBUFFERPROC) (GLenum, GLuint);
    typedef void (APIENTRY * PFNGLBUFFERDATAPROC) (GLenum, GLsizeiptr, const GLvoid*, GLenum);
    typedef void (APIENTRY * PFNGLBINDRENDERBUFFERPROC) (GLenum, GLuint);
    typedef void (APIENTRY * PFNGLRENDERBUFFERSTORAGEPROC) (GLenum, GLenum, GLsizei, GLsizei);
    typedef void (APIENTRY * PFNGLRENDERBUFFERTEXTURE2DPROC) (GLenum, GLenum, GLenum, GLuint, GLint);
    typedef void (APIENTRY * PFNGLFRAMEBUFFERRENDERBUFFERPROC) (GLenum, GLenum, GLenum, GLuint);
    typedef void (APIENTRY * PFNGLBINDFRAMEBUFFERPROC) (GLenum, GLuint);
    typedef void (APIENTRY * PFNGLBUFFERSUBDATAPROC) (GLenum, GLintptr, GLsizeiptr, const GLvoid*);
    typedef void* (APIENTRY * PFNGLMAPBUFFERPROC) (GLenum, GLenum);
    typedef GLboolean (APIENTRY * PFNGLUNMAPBUFFERPROC) (GLenum);
    typedef void (APIENTRY * PFNGLACTIVETEXTUREPROC) (GLenum);
    typedef void (APIENTRY * PFNGLSTENCILFUNCSEPARATEPROC) (GLenum, GLenum, GLint, GLuint);
    typedef void (APIENTRY * PFNGLSTENCILOPSEPARATEPROC) (GLenum, GLenum, GLenum, GLenum);
    typedef void (APIENTRY * PFNGLBLENDFUNCSEPARATEPROC) (GLenum, GLenum, GLenum, GLenum);
    typedef void (APIENTRY * PFNGLBLENDEQUATIONSEPARATEPROC) (GLenum, GLenum);
    typedef void (APIENTRY * PFNGLDRAWBUFFERSPROC) (GLsizei, const GLenum*);
    typedef GLint (APIENTRY * PFNGLGETFRAGDATALOCATIONPROC) (GLuint, const char*);
    typedef void (APIENTRY * PFNGLBINDFRAGDATALOCATIONPROC) (GLuint, GLuint, const char*);

    PFNGLVERTEXATTRIBSETPROC glEnableVertexAttribArray = NULL;
    PFNGLVERTEXATTRIBSETPROC glDisableVertexAttribArray = NULL;
    PFNGLVERTEXATTRIBPTRPROC glVertexAttribPointer = NULL;
    PFNGLTEXPARAM2DPROC glCompressedTexImage2D = NULL;
    PFNGLCOMPRTEXSUB2DPROC glCompressedTexSubImage2D = NULL;
    PFNGLGENBUFFERSPROC glGenBuffersARB = NULL;
    PFNGLDELETEBUFFERSPROC glDeleteBuffersARB = NULL;
    PFNGLBINDBUFFERPROC glBindBufferARB = NULL;
    PFNGLBUFFERDATAPROC glBufferDataARB = NULL;
    PFNGLGENRENDERBUFFERSPROC glGenRenderbuffers = NULL;
    PFNGLBINDRENDERBUFFERPROC glBindRenderbuffer = NULL;
    PFNGLRENDERBUFFERSTORAGEPROC glRenderbufferStorage = NULL;
    PFNGLRENDERBUFFERTEXTURE2DPROC glFramebufferTexture2D = NULL;
    PFNGLFRAMEBUFFERRENDERBUFFERPROC glFramebufferRenderbuffer = NULL;
    PFNGLGENFRAMEBUFFERSPROC glGenFramebuffers = NULL;
    PFNGLBINDFRAMEBUFFERPROC glBindFramebuffer = NULL;
    PFNGLDELETEFRAMEBUFFERSPROC glDeleteFramebuffers = NULL;
    PFNGLDELETERENDERBUFFERSPROC glDeleteRenderbuffers = NULL;
    PFNGLBUFFERSUBDATAPROC glBufferSubDataARB = NULL;
    PFNGLMAPBUFFERPROC glMapBufferARB = NULL;
    PFNGLUNMAPBUFFERPROC glUnmapBufferARB = NULL;
    PFNGLACTIVETEXTUREPROC glActiveTexture = NULL;
    PFNGLCHECKFRAMEBUFFERSTATUSPROC glCheckFramebufferStatus = NULL;
    PFNGLSTENCILFUNCSEPARATEPROC glStencilFuncSeparate = NULL;
    PFNGLSTENCILOPSEPARATEPROC glStencilOpSeparate = NULL;
    PFNGLBLENDFUNCSEPARATEPROC glBlendFuncSeparate = NULL;
    PFNGLBLENDEQUATIONSEPARATEPROC glBlendEquationSeparate = NULL;

    PFNGLGETACTIVEATTRIBPROC glGetActiveAttrib = NULL;
    PFNGLGETATTRIBLOCATIONPROC glGetAttribLocation = NULL;
    PFNGLCREATESHADERPROC glCreateShader = NULL;
    PFNGLSHADERSOURCEPROC glShaderSource = NULL;
    PFNGLCOMPILESHADERPROC glCompileShader = NULL;
    PFNGLGETSHADERIVPROC glGetShaderiv = NULL;
    PFNGLGETSHADERINFOLOGPROC glGetShaderInfoLog = NULL;
    PFNGLGETPROGRAMINFOLOGPROC glGetProgramInfoLog = NULL;
    PFNGLDELETESHADERPROC glDeleteShader = NULL;
    PFNGLCREATEPROGRAMPROC glCreateProgram = NULL;
    PFNGLATTACHSHADERPROC glAttachShader = NULL;
    PFNGLLINKPROGRAMPROC glLinkProgram = NULL;
    PFNGLDELETEPROGRAMPROC glDeleteProgram = NULL;
    PFNGLUSEPROGRAMPROC glUseProgram = NULL;
    PFNGLGETPROGRAMIVPROC glGetProgramiv = NULL;
    PFNGLGETACTIVEUNIFORMPROC glGetActiveUniform = NULL;
    PFNGLGETUNIFORMLOCATIONPROC glGetUniformLocation = NULL;
    PFNGLUNIFORM4FVPROC glUniform4fv = NULL;
    PFNGLUNIFORMMATRIX4FVPROC glUniformMatrix4fv = NULL;
    PFNGLUNIFORM1IPROC glUniform1i = NULL;

    PFNGLTEXSUBIMAGE3DPROC           glTexSubImage3D = NULL;
    PFNGLTEXIMAGE3DPROC              glTexImage3D = NULL;
    PFNGLCOMPRESSEDTEXIMAGE3DPROC    glCompressedTexImage3D = NULL;
    PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC glCompressedTexSubImage3D = NULL;

    // Compute
    PFNGLDISPATCHCOMPUTEPROC      glDispatchCompute      = NULL;
    PFNGLDRAWELEMENTSINDIRECTPROC glDrawElementsIndirect = NULL;
    PFNGLMEMORYBARRIERPROC        glMemoryBarrier        = NULL;
    PFNGLBINDIMAGETEXTUREPROC     glBindImageTexture     = NULL;

    // Uniform buffer objects
    PFNGLBINDBUFFERBASEPROC          glBindBufferBase          = NULL;
    PFNGLBUFFERDATAPROC              glBufferData              = NULL;
    PFNGLGETINTEGERI_VPROC           glGetIntegeri_v           = NULL;
    PFNGLGETUNIFORMBLOCKINDEXPROC    glGetUniformBlockIndex    = NULL;
    PFNGLGETACTIVEUNIFORMBLOCKIVPROC glGetActiveUniformBlockiv = NULL;
    PFNGLGETACTIVEUNIFORMSIVPROC     glGetActiveUniformsiv     = NULL;
    PFNGLGENBUFFERSPROC              glGenBuffers              = NULL;
    PFNGLBINDBUFFERPROC              glBindBuffer              = NULL;
    PFNGLUNIFORMBLOCKBINDINGPROC     glUniformBlockBinding     = NULL;

    #if !defined(GL_ES_VERSION_2_0)
        PFNGLGETSTRINGIPROC glGetStringi = NULL;
        PFNGLGENVERTEXARRAYSPROC glGenVertexArrays = NULL;
        PFNGLBINDVERTEXARRAYPROC glBindVertexArray = NULL;
        PFNGLDRAWBUFFERSPROC glDrawBuffers = NULL;
        PFNGLGETFRAGDATALOCATIONPROC glGetFragDataLocation = NULL;
        PFNGLBINDFRAGDATALOCATIONPROC glBindFragDataLocation = NULL;
        PFNGLDRAWARRAYSINSTANCEDPROC glDrawArraysInstanced = NULL;
        PFNGLDRAWELEMENTSINSTANCEDPROC glDrawElementsInstanced = NULL;
        PFNGLVERTEXATTRIBDIVISORPROC glVertexAttribDivisor = NULL;
    #endif
#elif defined(__EMSCRIPTEN__)
    #include <GL/glext.h>
    #if defined GL_ES_VERSION_2_0
        #undef GL_ARRAY_BUFFER_ARB
        #undef GL_ELEMENT_ARRAY_BUFFER_ARB
    #endif
#else
    #error "Platform not supported."
#endif

// OpenGLES compatibility
#if defined(GL_ES_VERSION_2_0)
    #define glClearDepth glClearDepthf
    #define glGenBuffersARB glGenBuffers
    #define glDeleteBuffersARB glDeleteBuffers
    #define glBindBufferARB glBindBuffer
    #define glBufferDataARB glBufferData
    #define glBufferSubDataARB glBufferSubData
    #define glMapBufferARB glMapBufferOES
    #define glUnmapBufferARB glUnmapBufferOES
    #define GL_ARRAY_BUFFER_ARB GL_ARRAY_BUFFER
    #define GL_ELEMENT_ARRAY_BUFFER_ARB GL_ELEMENT_ARRAY_BUFFER
    #define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F

    #ifdef ANDROID
        #define glBindVertexArray glBindVertexArrayOES
        #define glGenVertexArrays glGenVertexArraysOES
    #endif
#endif

DM_PROPERTY_EXTERN(rmtp_DrawCalls);
DM_PROPERTY_EXTERN(rmtp_DispatchCalls);

namespace dmGraphics
{
    using namespace dmVMath;

    static const char* BASE_OUTPUT_NAME = "_DMENGINE_GENERATED_gl_FragColor";

    #define TO_STR_CASE(x) case x: return #x;
    static const char* GetGLErrorLiteral(GLint err)
    {
        switch(err)
        {
            TO_STR_CASE(GL_NO_ERROR);
            TO_STR_CASE(GL_INVALID_ENUM);
            TO_STR_CASE(GL_INVALID_VALUE);
            TO_STR_CASE(GL_INVALID_OPERATION);
            TO_STR_CASE(GL_INVALID_FRAMEBUFFER_OPERATION);
            TO_STR_CASE(GL_OUT_OF_MEMORY);
            // These are not available by the gl headers we are using currently
            // but left for posterity
            // TO_STR_CASE(GL_STACK_UNDERFLOW);
            // TO_STR_CASE(GL_STACK_OVERFLOW);
        }
        return "<unknown-gl-error>";
    }
    #undef TO_STR_CASE

    static inline void LogGLError(GLint err, const char* fnname, int line)
    {
        dmLogError("%s(%d): gl error %d: %s\n", fnname, line, err, GetGLErrorLiteral(err));
    }

// We use defines here so that we get a callstack from the correct function

// The graphics context can be lost while a frame is still in flight (WebGL, GL_KHR_robustness):
// GL then reports one of these codes and every call is a no-op until the context is restored —
// not a programming error, so don't assert on it.
#define DMGRAPHICS_GL_ERROR_CONTEXT_LOST       0x0507
#define DMGRAPHICS_GL_ERROR_CONTEXT_LOST_WEBGL 0x9242

#if !defined(ANDROID)

#define CHECK_GL_ERROR \
    { \
        if(g_Context->m_BaseContext.m_VerifyGraphicsCalls) { \
            GLint err = glGetError(); \
            if (err != 0) \
            { \
                if (err == DMGRAPHICS_GL_ERROR_CONTEXT_LOST || err == DMGRAPHICS_GL_ERROR_CONTEXT_LOST_WEBGL) { \
                    dmLogWarning("OpenGL context lost (%s:%d)", __FUNCTION__, __LINE__); \
                } else { \
                    LogGLError(err, __FUNCTION__, __LINE__); \
                    assert(0); \
                } \
            } \
        } \
    }

#else

// GL_OUT_OF_MEMORY==1285
// Due to the fact that Android can start destroying the surface while we have a frame render in flight,
// we need to not assert on this and instead wait for the proper APP_CMD_* event
#define CHECK_GL_ERROR \
    { \
        if(g_Context->m_BaseContext.m_VerifyGraphicsCalls) { \
            GLint err = glGetError(); \
            if (err != 0) \
            { \
                LogGLError(err, __FUNCTION__, __LINE__); \
                if (err == GL_OUT_OF_MEMORY) { \
                    dmLogWarning("Signs of surface being destroyed. skipping assert.");\
                    if (dmPlatform::AndroidVerifySurface(g_Context->m_BaseContext.m_Window)) { \
                        assert(0); \
                    } \
                } else { \
                    assert(0); \
                } \
            } \
        } \
    }

#endif

static void OpenGLClearGLError()
{
    GLint err = glGetError();
    while (err != 0)
    {
        err = glGetError();
    }
}

#if defined(ANDROID)
static bool OpenGLValidateASTCSupport()
{
    // One opaque white ASTC 4x4 block.
    static const unsigned char astc_texture_data[] = {
        0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
    };

    GLint previous_texture_binding = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture_binding);
    OpenGLClearGLError();

    dmLogInfo("Checking ASTC support. May produce GL error.");
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glCompressedTexImage2D(GL_TEXTURE_2D, 0, DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR,
        4, 4, 0, (GLsizei) sizeof(astc_texture_data), astc_texture_data);

    GLint err = glGetError();

    glBindTexture(GL_TEXTURE_2D, (GLuint) previous_texture_binding);
    glDeleteTextures(1, &texture);
    OpenGLClearGLError();

    if (err != 0)
    {
        dmLogWarning("ASTC texture support reported by driver, but a 4x4 ASTC texture upload failed with %s. Disabling ASTC texture support.",
            GetGLErrorLiteral(err));
        return false;
    }

    return true;
}
#endif

#if defined(__EMSCRIPTEN__)
static bool OpenGLValidateASTCArraySupport()
{
    // Two opaque white ASTC 4x4 blocks, one per array layer.
    static const unsigned char astc_texture_data[] = {
        0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,

        0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF

    };

    dmLogInfo("Checking ASTC Array support. May produce GL error.");

    GLint previous_texture_binding = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &previous_texture_binding);
    OpenGLClearGLError();

    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
    DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D(GL_TEXTURE_2D_ARRAY, 0, DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR,
        4, 4, 2, 0, (GLsizei) sizeof(astc_texture_data), astc_texture_data);

    GLint err = glGetError();

    glBindTexture(GL_TEXTURE_2D_ARRAY, (GLuint) previous_texture_binding);
    glDeleteTextures(1, &texture);
    OpenGLClearGLError();

    return err == 0;
}
#endif

#define CLEAR_GL_ERROR { if(g_Context->m_BaseContext.m_VerifyGraphicsCalls) OpenGLClearGLError(); }

static void LogFrameBufferError(GLenum status)
{
    switch (status)
    {
#ifdef GL_FRAMEBUFFER_UNDEFINED
        case GL_FRAMEBUFFER_UNDEFINED:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_UNDEFINED, "GL_FRAMEBUFFER_UNDEFINED");
            break;
#endif
        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT, "GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT");
            break;
        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT, "GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT");
            break;
// glDrawBuffer() not available in ES 2.0
#ifdef GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER
        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER, "GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER");
            break;
#endif

// glReadBuffer() not available in ES 2.0
#ifdef GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER
        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER, "GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER");
            break;
#endif

        case GL_FRAMEBUFFER_UNSUPPORTED:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_UNSUPPORTED, "GL_FRAMEBUFFER_UNSUPPORTED");
            break;

#ifdef GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE
        case GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE, "GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE");
            break;
#endif

#if defined(GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_APPLE) && !defined(GL_ES_VERSION_3_0)
        case GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_APPLE:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_APPLE, "GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_APPLE");
            break;
#endif


#ifdef GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT
        case GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT, "GL_FRAMEBUFFER_INCOMPLETE_LAYER_TARGETS_EXT");
            break;
#endif


#ifdef GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS
        case GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS:
            dmLogError("gl error %d: %s", GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS, "GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS");
            break;
#endif

        default:
            dmLogError("gl error 0x%08x: <unknown>", status);
            break;
    }
}

// The graphics context can be lost while a frame is still in flight (WebGL dispatches the loss
// event only after the current tick, so the engine renders up to one full frame on an already
// lost context). Every GL call is a no-op then and framebuffer status queries fail — that is
// not a programming error, so the asserting validation macros below must stand down for it.
// Mirrors the Android surface-destroyed handling in CHECK_GL_ERROR.
static inline bool IsNativeContextLost()
{
#if defined(__EMSCRIPTEN__)
    EMSCRIPTEN_WEBGL_CONTEXT_HANDLE ctx = emscripten_webgl_get_current_context();
    return ctx == 0 || emscripten_is_webgl_context_lost(ctx);
#else
    return false;
#endif
}

#if !defined(ANDROID)

#define CHECK_GL_FRAMEBUFFER_ERROR \
    { \
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER); \
        if (status != GL_FRAMEBUFFER_COMPLETE) \
        { \
            if (status == 0 || IsNativeContextLost()) \
            { \
                dmLogWarning("glCheckFramebufferStatus failed (graphics context lost)"); \
            } \
            else \
            { \
                LogFrameBufferError(status);\
                assert(false);\
            } \
        } \
    } \

#else

// Android may invalidate the EGL surface while a GL operation is in flight.
// Verify the surface before treating an incomplete framebuffer as a fatal
// render-target error, mirroring the lifecycle handling in CHECK_GL_ERROR.
#define CHECK_GL_FRAMEBUFFER_ERROR \
    { \
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER); \
        if (status != GL_FRAMEBUFFER_COMPLETE) \
        { \
            LogFrameBufferError(status);\
            if (dmPlatform::AndroidVerifySurface(g_Context->m_BaseContext.m_Window)) \
            { \
                assert(false);\
            } \
            else \
            { \
                dmLogWarning("Framebuffer incomplete while Android surface is being destroyed. Skipping assert.");\
            } \
        } \
    } \

#endif

    static GraphicsAdapterFunctionTable OpenGLRegisterFunctionTable();
    static bool                         OpenGLIsSupported();
    static HContext                     OpenGLGetContext();
    static void                         OpenGLSetRenderTarget(HContext context, HRenderTarget render_target, const RenderTargetBindingParams& params);

    #if defined(DM_GRAPHICS_USE_OPENGLES)
    static GraphicsAdapter g_opengl_adapter(ADAPTER_FAMILY_OPENGLES);
    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterOpenGLES, &g_opengl_adapter, OpenGLIsSupported, OpenGLRegisterFunctionTable, OpenGLGetContext, ADAPTER_FAMILY_PRIORITY_OPENGLES);
    #else
    static GraphicsAdapter g_opengl_adapter(ADAPTER_FAMILY_OPENGL);
    DM_REGISTER_GRAPHICS_ADAPTER(GraphicsAdapterOpenGL, &g_opengl_adapter, OpenGLIsSupported, OpenGLRegisterFunctionTable, OpenGLGetContext, ADAPTER_FAMILY_PRIORITY_OPENGL);
    #endif

    static void PostDeleteTextures(OpenGLContext*, bool);
    static bool OpenGLInitialize(HContext _context, const ContextParams& params);
    static void OpenGLCloseWindow(HContext context);

    extern GLenum TEXTURE_UNIT_NAMES[32];

    // Cross-platform OpenGL/ES extension points. We define our own function pointer typedefs to handle the combination of statically or dynamically linked or core functionality.
    // The alternative is a matrix of conditional typedefs, linked statically/dynamically or core. OpenGL function prototypes does not change, so this is safe.
    typedef void (* DM_PFNGLINVALIDATEFRAMEBUFFERPROC) (GLenum target, GLsizei numAttachments, const GLenum *attachments);
    DM_PFNGLINVALIDATEFRAMEBUFFERPROC PFN_glInvalidateFramebuffer = NULL;

    typedef void (* DM_PFNGLDRAWBUFFERSPROC) (GLsizei n, const GLenum *bufs);
    DM_PFNGLDRAWBUFFERSPROC PFN_glDrawBuffers = NULL;

    typedef void (* DM_PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC) (GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height);
    DM_PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC PFN_glRenderbufferStorageMultisample = NULL;

    typedef void (* DM_PFNGLBLITFRAMEBUFFERPROC) (GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter);
    DM_PFNGLBLITFRAMEBUFFERPROC PFN_glBlitFramebuffer = NULL;

    typedef void (* DM_PFNGLREADBUFFERPROC) (GLenum src);
    DM_PFNGLREADBUFFERPROC PFN_glReadBuffer = NULL;
    typedef void (*DM_PFNGLFRAMEBUFFERTEXTURELAYERPROC)(GLenum, GLenum, GLuint, GLint, GLint);
    static DM_PFNGLFRAMEBUFFERTEXTURELAYERPROC PFN_glFramebufferTextureLayer = 0;

#if defined(GL_DOUBLEBUFFER)
    typedef PFNGLENABLEIPROC DM_PFNGLINDEXEDSTATEPROC;
#else
    typedef void (* DM_PFNGLINDEXEDSTATEPROC) (GLenum target, GLuint index);
#endif
    static DM_PFNGLINDEXEDSTATEPROC PFN_glEnablei = 0;
    static DM_PFNGLINDEXEDSTATEPROC PFN_glDisablei = 0;

    // Note: This is necessary for webgl and android to work since we don't load core functions with emsc,
    //       however we might want to do this the other way around perhaps? i.e special case for webgl
    //       and load functions like this for all other platforms.
#ifdef ANDROID
    typedef void (* DM_PFNGLTEXSUBIMAGE3DPROC) (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels);
    DM_PFNGLTEXSUBIMAGE3DPROC PFN_glTexSubImage3D = NULL;

    typedef void (* DM_PFNGLTEXIMAGE3DPROC) (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format, GLenum type, const void *pixels);
    DM_PFNGLTEXIMAGE3DPROC PFN_glTexImage3D = NULL;

    typedef void (* DM_PFNGLCOMPRESSEDTEXIMAGE3DPROC) (GLenum target, GLint level, GLenum internalformat, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLsizei imageSize, const void *data);
    DM_PFNGLCOMPRESSEDTEXIMAGE3DPROC PFN_glCompressedTexImage3D = NULL;

    typedef void (* DM_PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC) (GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint zoffset, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLsizei imageSize, const void *data);
    DM_PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC PFN_glCompressedTexSubImage3D = NULL;

    typedef void (* DM_PFNGLDRAWARRAYSINSTANCEDPROC) (GLenum mode, GLint first, GLsizei count, GLsizei primcount);
    DM_PFNGLDRAWARRAYSINSTANCEDPROC PFN_glDrawArraysInstanced = NULL;

    typedef void (* DM_PFNGLDRAWELEMENTSINSTANCEDPROC) (GLenum mode, GLsizei count, GLenum type, const GLvoid *indices, GLsizei primcount);
    DM_PFNGLDRAWELEMENTSINSTANCEDPROC PFN_glDrawElementsInstanced = NULL;

    typedef void (* DM_PFNGLVERTEXATTRIBDIVISORPROC) (GLuint index, GLuint divisor);
    DM_PFNGLVERTEXATTRIBDIVISORPROC PFN_glVertexAttribDivisor = NULL;

    typedef void (* DM_PFNGLMEMORYBARRIERPROC) (GLbitfield barriers);
    DM_PFNGLMEMORYBARRIERPROC glMemoryBarrier = NULL;

    typedef void (* DM_PFNGLDISPATCHCOMPUTEPROC) (GLuint num_groups_x, GLuint num_groups_y, GLuint num_groups_z);
    DM_PFNGLDISPATCHCOMPUTEPROC glDispatchCompute = NULL;

    typedef void (* DM_PFNGLDRAWELEMENTSINDIRECTPROC) (GLenum mode, GLenum type, const void* indirect);
    DM_PFNGLDRAWELEMENTSINDIRECTPROC glDrawElementsIndirect = NULL;

    typedef void (* DM_PFNGLBINDIMAGETEXTUREPROC) (GLuint unit, GLuint texture, GLint level, GLboolean layered, GLint layer, GLenum access, GLenum format);
    DM_PFNGLBINDIMAGETEXTUREPROC glBindImageTexture = NULL;

    typedef void (* DM_PFNGLBINDBUFFERBASEPROC) (GLenum target, GLuint index, GLuint buffer);
    DM_PFNGLBINDBUFFERBASEPROC glBindBufferBase = NULL;

    typedef GLuint (* DM_PFNGLGETUNIFORMBLOCKINDEXPROC) (GLuint program, const GLchar *uniformBlockName);
    DM_PFNGLGETUNIFORMBLOCKINDEXPROC glGetUniformBlockIndex = NULL;

    typedef void (* DM_PFNGLGETACTIVEUNIFORMBLOCKIVPROC) (GLuint program, GLuint uniformBlockIndex, GLenum pname, GLint *params);
    DM_PFNGLGETACTIVEUNIFORMBLOCKIVPROC glGetActiveUniformBlockiv = NULL;

    typedef void (* DM_PFNGLGETACTIVEUNIFORMSIVPROC) (GLuint program, GLsizei uniformCount, const GLuint *uniformIndices, GLenum pname, GLint *params);
    DM_PFNGLGETACTIVEUNIFORMSIVPROC glGetActiveUniformsiv = NULL;

    typedef void (* DM_PFNGLUNIFORMBLOCKBINDINGPROC) (GLuint program, GLuint uniformBlockIndex, GLuint uniformBlockBinding);
    DM_PFNGLUNIFORMBLOCKBINDINGPROC glUniformBlockBinding = NULL;
#endif

    OpenGLContext* g_Context = 0x0;

    static inline GLint OpenGLGetInteger(GLenum pname)
    {
        GLint v = 0;
        glGetIntegerv(pname, &v);
        CLEAR_GL_ERROR;
        return v;
    }

#if defined(GL_MAX_COMPUTE_WORK_GROUP_SIZE) && defined(DM_HAVE_OPENGL_COMPUTE_SUPPORT)
    static inline GLint OpenGLGetInteger(GLenum pname, GLuint index)
    {
        GLint v = 0;
        glGetIntegeri_v(pname, index, &v);
        CLEAR_GL_ERROR;
        return v;
    }
#endif

    static HOpenglID AddNewGLHandle(OpenGLContext* context, GLuint handle)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
        HOpenglID result_idx = context->m_GLHandlesData.m_AllGLHandles.Size();
        if (!context->m_GLHandlesData.m_FreeIndexes.Empty())
        {
            result_idx = context->m_GLHandlesData.m_FreeIndexes.Back();
            context->m_GLHandlesData.m_FreeIndexes.Pop();
        }
        else
        {
            if (context->m_GLHandlesData.m_AllGLHandles.Full())
            {
                context->m_GLHandlesData.m_AllGLHandles.OffsetCapacity(32);
            }
            context->m_GLHandlesData.m_AllGLHandles.Push(0);
        }

        context->m_GLHandlesData.m_AllGLHandles[result_idx] = handle;
        return result_idx;
    }

    static inline GLuint GetGLHandle(OpenGLContext* context, HOpenglID idx)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
        return context->m_GLHandlesData.m_AllGLHandles[idx];
    }

    static inline GLuint* GetGLHandlePointer(OpenGLContext* context, HOpenglID idx)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
        return &(context->m_GLHandlesData.m_AllGLHandles[idx]);
    }

    static inline void CleanupGLHandle(OpenGLContext* context, HOpenglID idx)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
        context->m_GLHandlesData.m_AllGLHandles[idx] = 0;
        if (context->m_GLHandlesData.m_FreeIndexes.Full())
        {
            context->m_GLHandlesData.m_FreeIndexes.OffsetCapacity(32);
        }
        context->m_GLHandlesData.m_FreeIndexes.Push(idx);
    }

    static inline void SetGLHandle(OpenGLContext* context, HOpenglID idx, GLuint handle)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
        context->m_GLHandlesData.m_AllGLHandles[idx] = handle;
    }

    // Phase A of context-loss recovery: if the GL object name behind an existing handle slot was
    // invalidated (set to 0 by OpenGLInvalidateGraphicsHandles), generate a fresh GL name into the
    // SAME slot so the engine-visible HOpenglID/HAssetHandle stays stable. Returns the valid GL name.
    static inline GLuint EnsureGLTexture(OpenGLContext* context, HOpenglID idx)
    {
        GLuint handle = GetGLHandle(context, idx);
        if (handle == 0)
        {
            glGenTextures(1, &handle);
            SetGLHandle(context, idx, handle);
        }
        return handle;
    }

    static inline GLuint EnsureGLBuffer(OpenGLContext* context, HOpenglID idx)
    {
        GLuint handle = GetGLHandle(context, idx);
        if (handle == 0)
        {
            glGenBuffersARB(1, &handle);
            SetGLHandle(context, idx, handle);
        }
        return handle;
    }

    static inline GLuint EnsureGLRenderbuffer(OpenGLContext* context, HOpenglID idx)
    {
        GLuint handle = GetGLHandle(context, idx);
        if (handle == 0)
        {
            glGenRenderbuffers(1, &handle);
            SetGLHandle(context, idx, handle);
        }
        return handle;
    }

    static inline GLuint EnsureGLFramebuffer(OpenGLContext* context, HOpenglID idx)
    {
        GLuint handle = GetGLHandle(context, idx);
        if (handle == 0)
        {
            glGenFramebuffers(1, &handle);
            SetGLHandle(context, idx, handle);
        }

        return handle;
    }

    // Returns 0 without vertex array object support
    static inline GLuint EnsureGLVertexArray(OpenGLContext* context, HOpenglID idx)
    {
        GLuint handle = GetGLHandle(context, idx);
        if (handle == 0 && glGenVertexArrays)
        {
            glGenVertexArrays(1, &handle);
            SetGLHandle(context, idx, handle);
        }

        return handle;
    }

    // Uniform buffers have no resource to reload them from, so a regenerated buffer is filled
    // with the content last written to it. A name made while the context is lost is dropped by
    // the restore, and the buffer is filled again on the restored context.
    static GLuint EnsureGLUniformBuffer(OpenGLContext* context, OpenGLUniformBuffer* ubo)
    {
        GLuint handle = GetGLHandle(context, ubo->m_Id);
        if (handle == 0)
        {
            glGenBuffers(1, &handle);
            if (handle != 0)
            {
                SetGLHandle(context, ubo->m_Id, handle);
                glBindBuffer(GL_UNIFORM_BUFFER, handle);
                glBufferData(GL_UNIFORM_BUFFER, ubo->m_BaseUniformBuffer.m_Size, ubo->m_Data, GL_STATIC_DRAW);
                glBindBuffer(GL_UNIFORM_BUFFER, 0);
            }
        }
        return handle;
    }

    static void ApplySamplerState(OpenGLContext* context, const OpenGLTexture* texture);

#if defined(__EMSCRIPTEN__)
    // Enables all official WebGL extensions on the current context. Called at initialization,
    // and again after a lost WebGL context has been restored: extension objects returned by
    // getExtension() are invalidated together with the lost context, and emscripten caches them
    // in closures on the GL context at creation time (GL.initExtensions is one-shot), so they
    // must be re-enabled explicitly — otherwise VAO/instancing (WebGL1) and compressed texture
    // formats stay dead after the restore. emscripten_webgl_enable_extension re-fetches the
    // extension object unconditionally.
    static void OpenGLEnableWebGLExtensions()
    {
        EMSCRIPTEN_WEBGL_CONTEXT_HANDLE emscripten_ctx = emscripten_webgl_get_current_context();
        assert(emscripten_ctx != 0 && "Unable to get GL context from emscripten.");

        // These are all the available official webgl extensions, taken from this list:
        // https://developer.mozilla.org/en-US/docs/Web/API/WebGL_API/Using_Extensions
        emscripten_webgl_enable_extension(emscripten_ctx, "ANGLE_instanced_arrays");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_blend_minmax");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_color_buffer_float");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_color_buffer_half_float");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_disjoint_timer_query");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_float_blend");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_frag_depth");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_shader_texture_lod");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_sRGB");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_texture_compression_bptc");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_texture_compression_rgtc");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_texture_filter_anisotropic");
        emscripten_webgl_enable_extension(emscripten_ctx, "EXT_texture_norm16");
        emscripten_webgl_enable_extension(emscripten_ctx, "KHR_parallel_shader_compile");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_element_index_uint");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_fbo_render_mipmap");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_standard_derivatives");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_texture_float");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_texture_float_linear");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_texture_half_float");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_texture_half_float_linear");
        emscripten_webgl_enable_extension(emscripten_ctx, "OES_vertex_array_object");
        emscripten_webgl_enable_extension(emscripten_ctx, "OVR_multiview2");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_color_buffer_float");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_astc");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_etc");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_etc1");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_pvrtc");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_s3tc");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_compressed_texture_s3tc_srgb");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_debug_renderer_info");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_debug_shaders");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_depth_texture");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_draw_buffers");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_lose_context");
        emscripten_webgl_enable_extension(emscripten_ctx, "WEBGL_multi_draw");
    }
#endif


    OpenGLContext::OpenGLContext(const ContextParams& params)
    {
        memset(this, 0, sizeof(*this));
        m_PendingTextureUploads.Clear(); // Restore the hash table's empty free list after zeroing the context.
        dmAtomicStore32(&m_References, 1);
        m_ModificationVersion     = 1;
        m_BaseContext.m_VerifyGraphicsCalls     = params.m_VerifyGraphicsCalls;
        m_BaseContext.m_PrintDeviceInfo         = params.m_PrintDeviceInfo;
        m_BaseContext.m_DefaultTextureMinFilter = params.m_DefaultTextureMinFilter;
        m_BaseContext.m_DefaultTextureMagFilter = params.m_DefaultTextureMagFilter;
        m_BaseContext.m_Width                   = params.m_Width;
        m_BaseContext.m_Height                  = params.m_Height;
        m_BaseContext.m_Window                  = params.m_Window;
        m_BaseContext.m_DisableDepthStencil     = params.m_DisableDepthStencil;
        m_JobContext                            = params.m_JobContext;

        // We need to have some sort of valid default filtering
        if (m_BaseContext.m_DefaultTextureMinFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMinFilter = TEXTURE_FILTER_LINEAR;
        if (m_BaseContext.m_DefaultTextureMagFilter == TEXTURE_FILTER_DEFAULT)
            m_BaseContext.m_DefaultTextureMagFilter = TEXTURE_FILTER_LINEAR;

        assert(dmPlatform::GetWindowStateParam(m_BaseContext.m_Window, WINDOW_STATE_OPENED));

        // Formats supported on all platforms
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_LUMINANCE_ALPHA;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_16BPP;
        m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_16BPP;
        m_IndexBufferFormatSupport |= 1 << INDEXBUFFER_FORMAT_16;

        m_GLHandlesData.m_AllGLHandles.SetCapacity(1024);
        m_GLHandlesData.m_FreeIndexes.SetCapacity(256);

        // Default scissor to cover the entire viewport
        m_ViewportRect[0] = 0;
        m_ViewportRect[1] = 0;
        m_ViewportRect[2] = (int32_t) m_BaseContext.m_Width;
        m_ViewportRect[3] = (int32_t) m_BaseContext.m_Height;
        m_ScissorRect[0] = 0;
        m_ScissorRect[1] = 0;
        m_ScissorRect[2] = (int32_t) m_BaseContext.m_Width;
        m_ScissorRect[3] = (int32_t) m_BaseContext.m_Height;
        memcpy(m_ScissorRectDirty, m_ScissorRect, sizeof(m_ScissorRect));

        DM_STATIC_ASSERT(sizeof(m_BaseContext.m_TextureFormatSupport) * 8 >= TEXTURE_FORMAT_COUNT, Invalid_Struct_Size );
    }

    static inline GLenum GetOpenGLCompareFunc(CompareFunc func)
    {
        switch (func)
        {
            case COMPARE_FUNC_NEVER:    return GL_NEVER;
            case COMPARE_FUNC_LESS:     return GL_LESS;
            case COMPARE_FUNC_LEQUAL:   return GL_LEQUAL;
            case COMPARE_FUNC_GREATER:  return GL_GREATER;
            case COMPARE_FUNC_GEQUAL:   return GL_GEQUAL;
            case COMPARE_FUNC_EQUAL:    return GL_EQUAL;
            case COMPARE_FUNC_NOTEQUAL: return GL_NOTEQUAL;
            case COMPARE_FUNC_ALWAYS:   return GL_ALWAYS;
            default:
                assert(0 && "Unsupported compare func");
                return GL_ALWAYS;
        }
    }

    static inline GLenum GetOpenGLState(State state)
    {
        switch (state)
        {
            case STATE_DEPTH_TEST:   return GL_DEPTH_TEST;
            case STATE_SCISSOR_TEST: return GL_SCISSOR_TEST;
            case STATE_STENCIL_TEST: return GL_STENCIL_TEST;
            case STATE_ALPHA_TEST:
            #if !defined(GL_ES_VERSION_2_0)
                return GL_ALPHA_TEST;
            #else
                return 0x0BC0;
            #endif
            case STATE_BLEND:               return GL_BLEND;
            case STATE_CULL_FACE:           return GL_CULL_FACE;
            case STATE_POLYGON_OFFSET_FILL: return GL_POLYGON_OFFSET_FILL;
            case STATE_ALPHA_TEST_SUPPORTED:
            #if !defined(GL_ES_VERSION_2_0)
                return 1;
            #else
                return 0;
            #endif
            default:
                assert(0 && "Unsupported GL state");
                return 0;
        }
    }

    static inline GLenum GetOpenGLFaceTypeFunc(FaceType face_type)
    {
        switch (face_type)
        {
            case FACE_TYPE_FRONT:          return GL_FRONT;
            case FACE_TYPE_BACK:           return GL_BACK;
            case FACE_TYPE_FRONT_AND_BACK: return GL_FRONT_AND_BACK;
            default:
                assert(0 && "Unsupported face type");
                return GL_FRONT;
        }
    }

    static inline GLenum GetOpenGLFaceWinding(FaceWinding winding)
    {
        switch (winding)
        {
            case FACE_WINDING_CCW: return GL_CCW;
            case FACE_WINDING_CW:  return GL_CW;
            default:
                assert(0 && "Unsupported face winding");
                return GL_CCW;
        }
    }

    static inline GLenum GetOpenGLStencilOp(StencilOp op)
    {
        switch (op)
        {
            case STENCIL_OP_KEEP:      return GL_KEEP;
            case STENCIL_OP_ZERO:      return GL_ZERO;
            case STENCIL_OP_REPLACE:   return GL_REPLACE;
            case STENCIL_OP_INCR:      return GL_INCR;
            case STENCIL_OP_INCR_WRAP: return GL_INCR_WRAP;
            case STENCIL_OP_DECR:      return GL_DECR;
            case STENCIL_OP_DECR_WRAP: return GL_DECR_WRAP;
            case STENCIL_OP_INVERT:    return GL_INVERT;
            default:
                assert(0 && "Unsupported stencil op");
                return GL_KEEP;
        }
    }

    static inline GLenum GetOpenGLBlendFactor(BlendFactor factor)
    {
        switch (factor)
        {
            case BLEND_FACTOR_ZERO:                     return GL_ZERO;
            case BLEND_FACTOR_ONE:                      return GL_ONE;
            case BLEND_FACTOR_SRC_COLOR:                return GL_SRC_COLOR;
            case BLEND_FACTOR_ONE_MINUS_SRC_COLOR:      return GL_ONE_MINUS_SRC_COLOR;
            case BLEND_FACTOR_DST_COLOR:                return GL_DST_COLOR;
            case BLEND_FACTOR_ONE_MINUS_DST_COLOR:      return GL_ONE_MINUS_DST_COLOR;
            case BLEND_FACTOR_SRC_ALPHA:                return GL_SRC_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_SRC_ALPHA:      return GL_ONE_MINUS_SRC_ALPHA;
            case BLEND_FACTOR_DST_ALPHA:                return GL_DST_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_DST_ALPHA:      return GL_ONE_MINUS_DST_ALPHA;
            case BLEND_FACTOR_SRC_ALPHA_SATURATE:       return GL_SRC_ALPHA_SATURATE;
        #if !defined (GL_ARB_imaging)
            case BLEND_FACTOR_CONSTANT_COLOR:           return 0x8001;
            case BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: return 0x8002;
            case BLEND_FACTOR_CONSTANT_ALPHA:           return 0x8003;
            case BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return 0x8004;
        #else
            case BLEND_FACTOR_CONSTANT_COLOR:           return GL_CONSTANT_COLOR;
            case BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR: return GL_ONE_MINUS_CONSTANT_COLOR;
            case BLEND_FACTOR_CONSTANT_ALPHA:           return GL_CONSTANT_ALPHA;
            case BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA: return GL_ONE_MINUS_CONSTANT_ALPHA;
        #endif
            default:
                assert(0 && "Unsupported blend factor");
                return GL_ONE;
        }
    }

    static inline GLenum GetOpenGLBlendEquation(BlendEquation equation)
    {
        switch (equation)
        {
            case BLEND_EQUATION_ADD:              return GL_FUNC_ADD;
            case BLEND_EQUATION_SUBTRACT:         return GL_FUNC_SUBTRACT;
            case BLEND_EQUATION_REVERSE_SUBTRACT: return GL_FUNC_REVERSE_SUBTRACT;
            case BLEND_EQUATION_MIN:              return GL_MIN;
            case BLEND_EQUATION_MAX:              return GL_MAX;
            default:
                assert(0 && "Unsupported blend equation");
                return GL_FUNC_ADD;
        }
    }

    static void ApplyPipelineState(OpenGLContext* context)
    {
        PipelineState& ps_applied = context->m_PipelineState;
        PipelineState ps_dirty    = context->m_PipelineStateDirty;
        if (context->m_BaseContext.m_DisableDepthStencil && !context->m_BaseContext.m_BoundRenderTarget)
        {
            // Window systems may supply a pixel format with depth/stencil even when zero bits were requested.
            ps_dirty.m_DepthTestEnabled = 0;
            ps_dirty.m_StencilEnabled   = 0;
        }

        const bool apply_all = context->m_PipelineStateUnknown;
        #define HAS_CHANGED(name) (apply_all || ps_applied.name != ps_dirty.name)

        // Enable/disable fixed pipeline states that are tracked in PipelineState
        if (HAS_CHANGED(m_DepthTestEnabled))
        {
            if (ps_dirty.m_DepthTestEnabled)
                glEnable(GetOpenGLState(STATE_DEPTH_TEST));
            else
                glDisable(GetOpenGLState(STATE_DEPTH_TEST));
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_ScissorTestEnabled))
        {
            if (ps_dirty.m_ScissorTestEnabled)
                glEnable(GetOpenGLState(STATE_SCISSOR_TEST));
            else
                glDisable(GetOpenGLState(STATE_SCISSOR_TEST));
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_StencilEnabled))
        {
            if (ps_dirty.m_StencilEnabled)
                glEnable(GetOpenGLState(STATE_STENCIL_TEST));
            else
                glDisable(GetOpenGLState(STATE_STENCIL_TEST));
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_BlendEnabled))
        {
            if (ps_dirty.m_BlendEnabled)
                glEnable(GetOpenGLState(STATE_BLEND));
            else
                glDisable(GetOpenGLState(STATE_BLEND));
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_CullFaceEnabled))
        {
            if (ps_dirty.m_CullFaceEnabled)
                glEnable(GetOpenGLState(STATE_CULL_FACE));
            else
                glDisable(GetOpenGLState(STATE_CULL_FACE));
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_PolygonOffsetFillEnabled))
        {
            if (ps_dirty.m_PolygonOffsetFillEnabled)
                glEnable(GetOpenGLState(STATE_POLYGON_OFFSET_FILL));
            else
                glDisable(GetOpenGLState(STATE_POLYGON_OFFSET_FILL));
            CHECK_GL_ERROR;
        }

        // Color write mask
        if (HAS_CHANGED(m_WriteColorMask))
        {
            GLboolean red   = (ps_dirty.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_R) != 0;
            GLboolean green = (ps_dirty.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_G) != 0;
            GLboolean blue  = (ps_dirty.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_B) != 0;
            GLboolean alpha = (ps_dirty.m_WriteColorMask & DM_GRAPHICS_STATE_WRITE_A) != 0;

            glColorMask(red, green, blue, alpha);
            CHECK_GL_ERROR;
        }

        // Depth write mask
        if (HAS_CHANGED(m_WriteDepth))
        {
            glDepthMask(ps_dirty.m_WriteDepth ? GL_TRUE : GL_FALSE);
            CHECK_GL_ERROR;
        }

        // Depth test function
        if (HAS_CHANGED(m_DepthTestFunc))
        {
            glDepthFunc(GetOpenGLCompareFunc((CompareFunc) ps_dirty.m_DepthTestFunc));
            CHECK_GL_ERROR;
        }

        // Blend factors
        if (HAS_CHANGED(m_BlendSrcFactor) || HAS_CHANGED(m_BlendDstFactor) ||
            HAS_CHANGED(m_BlendSrcFactorAlpha) || HAS_CHANGED(m_BlendDstFactorAlpha))
        {
            glBlendFuncSeparate(GetOpenGLBlendFactor((BlendFactor) ps_dirty.m_BlendSrcFactor),
                                GetOpenGLBlendFactor((BlendFactor) ps_dirty.m_BlendDstFactor),
                                GetOpenGLBlendFactor((BlendFactor) ps_dirty.m_BlendSrcFactorAlpha),
                                GetOpenGLBlendFactor((BlendFactor) ps_dirty.m_BlendDstFactorAlpha));
            CHECK_GL_ERROR;
        }

        // Blend equations
        if (HAS_CHANGED(m_BlendEquationColor) || HAS_CHANGED(m_BlendEquationAlpha))
        {
            glBlendEquationSeparate(GetOpenGLBlendEquation((BlendEquation) ps_dirty.m_BlendEquationColor),
                                    GetOpenGLBlendEquation((BlendEquation) ps_dirty.m_BlendEquationAlpha));
            CHECK_GL_ERROR;
        }

        // Stencil write mask
        if (HAS_CHANGED(m_StencilWriteMask))
        {
            glStencilMask((GLuint) ps_dirty.m_StencilWriteMask);
            CHECK_GL_ERROR;
        }

        // Stencil funcs (front/back share reference and compare mask)
        if (HAS_CHANGED(m_StencilFrontTestFunc) || HAS_CHANGED(m_StencilReference) || HAS_CHANGED(m_StencilCompareMask))
        {
            glStencilFuncSeparate(GetOpenGLFaceTypeFunc(FACE_TYPE_FRONT),
                                  GetOpenGLCompareFunc((CompareFunc) ps_dirty.m_StencilFrontTestFunc),
                                  ps_dirty.m_StencilReference,
                                  ps_dirty.m_StencilCompareMask);
            CHECK_GL_ERROR;
        }

        if (HAS_CHANGED(m_StencilBackTestFunc) || HAS_CHANGED(m_StencilReference) || HAS_CHANGED(m_StencilCompareMask))
        {
            glStencilFuncSeparate(GetOpenGLFaceTypeFunc(FACE_TYPE_BACK),
                                  GetOpenGLCompareFunc((CompareFunc) ps_dirty.m_StencilBackTestFunc),
                                  ps_dirty.m_StencilReference,
                                  ps_dirty.m_StencilCompareMask);
            CHECK_GL_ERROR;
        }

        // Stencil ops
        if (HAS_CHANGED(m_StencilFrontOpFail) || HAS_CHANGED(m_StencilFrontOpDepthFail) || HAS_CHANGED(m_StencilFrontOpPass)
            || HAS_CHANGED(m_StencilBackOpFail) || HAS_CHANGED(m_StencilBackOpDepthFail) || HAS_CHANGED(m_StencilBackOpPass))
        {
            if (HAS_CHANGED(m_StencilFrontOpFail) || HAS_CHANGED(m_StencilFrontOpDepthFail) || HAS_CHANGED(m_StencilFrontOpPass))
            {
                glStencilOpSeparate(GetOpenGLFaceTypeFunc(FACE_TYPE_FRONT),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilFrontOpFail),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilFrontOpDepthFail),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilFrontOpPass));
                CHECK_GL_ERROR;
            }

            if (HAS_CHANGED(m_StencilBackOpFail) || HAS_CHANGED(m_StencilBackOpDepthFail) || HAS_CHANGED(m_StencilBackOpPass))
            {
                glStencilOpSeparate(GetOpenGLFaceTypeFunc(FACE_TYPE_BACK),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilBackOpFail),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilBackOpDepthFail),
                                    GetOpenGLStencilOp((StencilOp) ps_dirty.m_StencilBackOpPass));
                CHECK_GL_ERROR;
            }
        }

        // Cull face type
        if (HAS_CHANGED(m_CullFaceType))
        {
            glCullFace(GetOpenGLFaceTypeFunc((FaceType) ps_dirty.m_CullFaceType));
            CHECK_GL_ERROR;
        }

        // Face winding
        if (HAS_CHANGED(m_FaceWinding))
        {
            glFrontFace(GetOpenGLFaceWinding((FaceWinding) ps_dirty.m_FaceWinding));
            CHECK_GL_ERROR;
        }

        // Scissor rectangle
        if (apply_all || memcmp(context->m_ScissorRect, context->m_ScissorRectDirty, sizeof(context->m_ScissorRect)) != 0)
        {
            glScissor((GLint) context->m_ScissorRectDirty[0],
                      (GLint) context->m_ScissorRectDirty[1],
                      (GLint) context->m_ScissorRectDirty[2],
                      (GLint) context->m_ScissorRectDirty[3]);
            CHECK_GL_ERROR;

            memcpy(context->m_ScissorRect, context->m_ScissorRectDirty, sizeof(context->m_ScissorRect));
        }

        ps_applied = ps_dirty;
        context->m_PipelineStateUnknown = 0;

        #undef HAS_CHANGED
    }

    static inline GLenum GetOpenGLPrimitiveType(PrimitiveType prim_type)
    {
        switch (prim_type)
        {
            case PRIMITIVE_LINES:          return GL_LINES;
            case PRIMITIVE_TRIANGLES:      return GL_TRIANGLES;
            case PRIMITIVE_TRIANGLE_STRIP: return GL_TRIANGLE_STRIP;
            default:
                assert(0 && "Unsupported primitive type");
                return GL_TRIANGLES;
        }
    }

    static inline GLenum GetOpenGLType(Type type)
    {
        switch (type)
        {
            case TYPE_BYTE:             return GL_BYTE;
            case TYPE_UNSIGNED_BYTE:    return GL_UNSIGNED_BYTE;
            case TYPE_SHORT:            return GL_SHORT;
            case TYPE_UNSIGNED_SHORT:   return GL_UNSIGNED_SHORT;
            case TYPE_INT:              return GL_INT;
            case TYPE_UNSIGNED_INT:     return GL_UNSIGNED_INT;
            case TYPE_FLOAT:            return GL_FLOAT;
            case TYPE_FLOAT_VEC4:       return GL_FLOAT_VEC4;
            case TYPE_FLOAT_MAT4:       return GL_FLOAT_MAT4;
            case TYPE_SAMPLER_2D:       return GL_SAMPLER_2D;
            case TYPE_SAMPLER_CUBE:     return GL_SAMPLER_CUBE;
            case TYPE_SAMPLER_2D_ARRAY: return DMGRAPHICS_SAMPLER_2D_ARRAY;
            case TYPE_IMAGE_2D:         return DMGRAPHICS_IMAGE_2D;
            default:
                assert(0 && "Unsupported graphics type");
                return 0;
        }
    }

    static Type GetGraphicsType(GLenum type)
    {
        switch(type)
        {
            case GL_BYTE:                     return TYPE_BYTE;
            case GL_UNSIGNED_BYTE:            return TYPE_UNSIGNED_BYTE;
            case GL_SHORT:                    return TYPE_SHORT;
            case GL_UNSIGNED_SHORT:           return TYPE_UNSIGNED_SHORT;
            case GL_INT:                      return TYPE_INT;
            case GL_UNSIGNED_INT:             return TYPE_UNSIGNED_INT;
            case GL_FLOAT:                    return TYPE_FLOAT;
            case GL_FLOAT_VEC2:               return TYPE_FLOAT_VEC2;
            case GL_FLOAT_VEC3:               return TYPE_FLOAT_VEC3;
            case GL_FLOAT_VEC4:               return TYPE_FLOAT_VEC4;
            case GL_FLOAT_MAT2:               return TYPE_FLOAT_MAT2;
            case GL_FLOAT_MAT3:               return TYPE_FLOAT_MAT3;
            case GL_FLOAT_MAT4:               return TYPE_FLOAT_MAT4;
            case GL_SAMPLER_2D:               return TYPE_SAMPLER_2D;
            case DMGRAPHICS_UNSIGNED_INT_SAMPLER_2D: return TYPE_SAMPLER_2D;
            case DMGRAPHICS_SAMPLER_2D_ARRAY: return TYPE_SAMPLER_2D_ARRAY;
            case GL_SAMPLER_CUBE:             return TYPE_SAMPLER_CUBE;
            case DMGRAPHICS_IMAGE_2D:         return TYPE_IMAGE_2D;
            case DMGRAPHICS_SAMPLER_3D:       return TYPE_SAMPLER_3D;
            case DMGRAPHICS_IMAGE_3D:         return TYPE_IMAGE_3D;
            default:break;
        }

        return (Type) -1;
    }

    static GLenum GetOpenGLTextureType(TextureType type)
    {
        switch(type)
        {
            case TEXTURE_TYPE_2D:         return GL_TEXTURE_2D;
            case TEXTURE_TYPE_2D_ARRAY:   return GL_TEXTURE_2D_ARRAY;
            case TEXTURE_TYPE_CUBE_MAP:   return GL_TEXTURE_CUBE_MAP;
            case TEXTURE_TYPE_IMAGE_2D:   return GL_TEXTURE_2D;
            case TEXTURE_TYPE_IMAGE_3D:   return GL_TEXTURE_3D;
            case TEXTURE_TYPE_3D:         return GL_TEXTURE_3D;
            case TEXTURE_TYPE_TEXTURE_3D: return GL_TEXTURE_3D;
            default:break;
        }
        return GL_FALSE;
    }

    enum AuxContextOperation
    {
        AUX_CONTEXT_ACQUIRE,
        AUX_CONTEXT_WAIT_FOR_UPLOADS,
        AUX_CONTEXT_RELEASE,
    };

    static int WorkerAuxContextRunner(HJobContext, HJob, void* _context, void* data)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        AuxContextOperation operation = (AuxContextOperation)(uintptr_t)data;
        assert(dmAtomicLoadAcquire32(&context->m_AuxContextJobPending));

        if (operation == AUX_CONTEXT_ACQUIRE)
        {
            context->m_AuxContext = dmPlatform::AcquireAuxContext(context->m_BaseContext.m_Window);
        }
        else if (operation == AUX_CONTEXT_RELEASE)
        {
            // All previously queued uploads have finished on this worker. Its share group is still current.
            PostDeleteTextures(context, true);
            dmPlatform::UnacquireAuxContext(context->m_BaseContext.m_Window, context->m_AuxContext);
            context->m_AuxContext = 0;
        }

        // The caller may use or destroy the context after observing completion.
        dmAtomicStoreRelease32(&context->m_AuxContextJobPending, 0);
        return 0;
    }

    static void RunAuxContextJob(OpenGLContext* context, AuxContextOperation operation)
    {
        if (!context->m_JobContext || (!context->m_AsyncProcessingSupport && !context->m_AuxContext))
        {
            return;
        }

        // TODO: If we have multiple workers, we need to either tag one of them as a graphics-only worker,
        //       or create multiple aux contexts and do an acquire for each of them.
        //       But since we only have one worker thread right now, we can leave that for when we have more.
        assert(JobSystemGetWorkerCount(context->m_JobContext) == 1);

        dmAtomicStore32(&context->m_AuxContextJobPending, 1);

        Job job = {0};
        job.m_Process = WorkerAuxContextRunner;
        job.m_Callback = 0;
        job.m_Context = (void*) context;
        job.m_Data = (void*)(uintptr_t)operation;

        HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
        JobSystemPushJob(context->m_JobContext, hjob);

        // Block until the job is done
        while (dmAtomicLoadAcquire32(&context->m_AuxContextJobPending))
        {
            dmTime::Sleep(100);
        }
    }

    static void OnNativeWindowClose(void* context)
    {
        OpenGLCloseWindow((HContext)context);
    }

    static HContext OpenGLNewContext(const ContextParams& params)
    {
        if (g_Context == 0x0)
        {
            g_Context = new OpenGLContext(params);

            if (OpenGLInitialize((HContext) g_Context, params))
            {
                dmPlatform::SetWindowWillCloseCallback(params.m_Window, { OnNativeWindowClose, g_Context });
                return (HContext) g_Context;
            }

            DeleteContext((HContext) g_Context);
        }
        return 0x0;
    }

    static void ReleaseOpenGLContext(OpenGLContext* context)
    {
        if (dmAtomicDecrement32(&context->m_References) == 1)
        {
            ResetSetTextureAsyncState(context->m_SetTextureAsyncState);
            if (context->m_GLHandlesData.m_Mutex)
            {
                dmMutex::Delete(context->m_GLHandlesData.m_Mutex);
            }

            if (context->m_BaseContext.m_AssetHandleContainerMutex)
            {
                dmMutex::Delete(context->m_BaseContext.m_AssetHandleContainerMutex);
            }

            delete context;
        }
    }

    static void OpenGLDeleteContext(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        if (context && !context->m_DeletingContext)
        {
            context->m_DeletingContext = true;
            OpenGLCloseWindow(_context);
            g_Context = 0x0;
            ReleaseOpenGLContext(context);
        }
    }

    static HContext OpenGLGetContext()
    {
        return (HContext) g_Context;
    }

    static bool OpenGLIsSupported()
    {
        return true;
    }

    static void OpenGLFinalize()
    {
    }

    static void StoreExtensions(HContext _context, const GLubyte* _extensions)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        context->m_ExtensionsString = strdup((const char*)_extensions);

        char* iter = 0;
        const char* next = dmStrTok(context->m_ExtensionsString, " ", &iter);
        while (next)
        {
            if (context->m_Extensions.Full())
                context->m_Extensions.OffsetCapacity(4);
            context->m_Extensions.Push(next);
            next = dmStrTok(0, " ", &iter);
        }
    }

    static bool OpenGLIsExtensionSupported(HContext _context, const char* extension)
    {
        /* Extension names should not have spaces. */
        const char* where = strchr(extension, ' ');
        if (where || *extension == '\0')
            return false;

        OpenGLContext* context = (OpenGLContext*) _context;

        uint32_t count = context->m_Extensions.Size();
        for (uint32_t i = 0; i < count; ++i)
        {
            if (strcmp(extension, context->m_Extensions[i]) == 0)
                return true;
        }
        return false;
    }

    static uint32_t OpenGLGetNumSupportedExtensions(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_Extensions.Size();
    }

    static const char* OpenGLGetSupportedExtension(HContext _context, uint32_t index)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_Extensions[index];
    }

    static uintptr_t GetExtProcAddress(const char* name, const char* extension_name, const char* core_name, HContext _context)
    {
        HWindow window = GetWindow(_context);

        /*
            Check in order
            1) ARB - Extensions officially approved by the OpenGL Architecture Review Board
            2) EXT - Extensions agreed upon by multiple OpenGL vendors
            3) OES - Vendor specific code for the OpenGL ES working group
            4) Optionally check as core function (if not GLES and core_name is set)
        */
        uintptr_t func = 0x0;

        if (extension_name)
        {
            static const char* ext_name_prefix_str[] = {"GL_ARB_", "GL_EXT_", "GL_OES_"};
            static const char* proc_name_postfix_str[] = {"ARB", "EXT", "OES"};
            char proc_str[256];
            for(uint32_t i = 0; i < sizeof(ext_name_prefix_str)/sizeof(*ext_name_prefix_str); ++i)
            {
                // Check for extension name string AND process function pointer. Either may be disabled (by vendor) so both must be valid!
                size_t l = dmStrlCpy(proc_str, ext_name_prefix_str[i], 8);
                dmStrlCpy(proc_str + l, extension_name, 256-l);

                if(!OpenGLIsExtensionSupported(_context, proc_str))
                {
                    continue;
                }

                l = dmStrlCpy(proc_str, name, 255);
                dmStrlCpy(proc_str + l, proc_name_postfix_str[i], 256-l);
                func = dmPlatform::GetProcAddress(window, proc_str);

                if(func != 0x0)
                {
                    break;
                }
            }
        }
    #if !defined(__EMSCRIPTEN__)
        if(func == 0 && core_name)
        {
            // On OpenGL, optionally check for core driver support if extension wasn't found (i.e extension has become part of core OpenGL)
            func = dmPlatform::GetProcAddress(window, core_name);
        }
    #endif

        return func;
    }

    static void LoadIndexedScissorFunctions(HContext context)
    {
        const char* enable = 0;
        const char* disable = 0;
        const uint16_t major = context->m_AdapterVersionMajor;
        const uint16_t minor = context->m_AdapterVersionMinor;
        if (major > 4 || (major == 4 && minor >= 1) || OpenGLIsExtensionSupported(context, "GL_ARB_viewport_array"))
        {
            enable = "glEnablei";
            disable = "glDisablei";
        }
        else if (OpenGLIsExtensionSupported(context, "GL_OES_viewport_array"))
        {
            enable = "glEnableiOES";
            disable = "glDisableiOES";
        }
        else if (OpenGLIsExtensionSupported(context, "GL_NV_viewport_array"))
        {
            enable = "glEnableiNV";
            disable = "glDisableiNV";
        }

        PFN_glEnablei = enable ? (DM_PFNGLINDEXEDSTATEPROC) dmPlatform::GetProcAddress(context->m_Window, enable) : 0;
        PFN_glDisablei = disable ? (DM_PFNGLINDEXEDSTATEPROC) dmPlatform::GetProcAddress(context->m_Window, disable) : 0;
    }

    static bool ValidateAsyncJobProcessing(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        // Test async texture access
        {
            TextureCreationParams tcp;
            tcp.m_Width = tcp.m_OriginalWidth = tcp.m_Height = tcp.m_OriginalHeight = 2;
            tcp.m_Type = TEXTURE_TYPE_2D;
            HTexture texture_handle = dmGraphics::NewTexture(_context, tcp);

            assert(ASSET_TYPE_TEXTURE == GetAssetType(texture_handle));
            OpenGLTexture* tex = (OpenGLTexture*) context->m_BaseContext.m_AssetHandleContainer.Get(texture_handle);

            DM_ALIGNED(16) const uint32_t data[] = { 0xff000000, 0x00ff0000, 0x0000ff00, 0x000000ff };
            TextureParams params;
            params.m_Format = TEXTURE_FORMAT_RGBA;
            params.m_Width = tcp.m_Width;
            params.m_Height = tcp.m_Height;
            params.m_Data = data;
            params.m_DataSize = sizeof(data);
            params.m_MipMap = 0;
            SetTextureAsync(_context, texture_handle, params, 0, 0);

            while(GetTextureStatusFlags(_context, texture_handle) & dmGraphics::TEXTURE_STATUS_DATA_PENDING)
            {
                dmTime::Sleep(100);
            }

            GLuint tex_handle = GetGLHandle(context, tex->m_TextureIds[0]);
            DM_ALIGNED(16) uint8_t gpu_data[sizeof(data)];
            memset(gpu_data, 0x0, sizeof(gpu_data));
            glBindTexture(GL_TEXTURE_2D, tex_handle);
            CHECK_GL_ERROR;

            GLuint osfb;
            glGenFramebuffers(1, &osfb);
            CHECK_GL_ERROR;
            glBindFramebuffer(GL_FRAMEBUFFER, osfb);
            CHECK_GL_ERROR;

            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex_handle, 0);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE)
            {
                GLint vp[4] = {
                    context->m_ViewportRect[0],
                    context->m_ViewportRect[1],
                    context->m_ViewportRect[2],
                    context->m_ViewportRect[3]
                };
                context->m_ViewportRect[0] = 0;
                context->m_ViewportRect[1] = 0;
                context->m_ViewportRect[2] = tcp.m_Width;
                context->m_ViewportRect[3] = tcp.m_Height;
                glViewport(0, 0, tcp.m_Width, tcp.m_Height);
                CHECK_GL_ERROR;
                glReadPixels(0, 0, tcp.m_Width, tcp.m_Height, GL_RGBA, GL_UNSIGNED_BYTE, gpu_data);
                context->m_ViewportRect[0] = vp[0];
                context->m_ViewportRect[1] = vp[1];
                context->m_ViewportRect[2] = vp[2];
                context->m_ViewportRect[3] = vp[3];
                glViewport(vp[0], vp[1], vp[2], vp[3]);
                CHECK_GL_ERROR;
            }
            else
            {
                dmLogDebug("ValidateAsyncJobProcessing glCheckFramebufferStatus failed (%d)", glCheckFramebufferStatus(GL_FRAMEBUFFER));
            }

            glBindTexture(GL_TEXTURE_2D, 0);
            CHECK_GL_ERROR;
            glBindFramebuffer(GL_FRAMEBUFFER, dmPlatform::OpenGLGetDefaultFramebufferId());
            CHECK_GL_ERROR;
            glDeleteFramebuffers(1, &osfb);
            DeleteTexture(_context, texture_handle);

            if(memcmp(data, gpu_data, sizeof(data))!=0)
            {
                dmLogDebug("ValidateAsyncJobProcessing cpu<->gpu data check failed. Unable to verify async texture access integrity.");
                return false;
            }
        }

        return true;
    }

    static void OpenGLPrintDeviceInfo(HContext _context)
    {
        #if defined(DM_GRAPHICS_USE_OPENGLES)
        dmLogInfo("Device: OpenGL ES");
        #else
        dmLogInfo("Device: OpenGL");
        #endif
        dmLogInfo("Renderer: %s", (char *) glGetString(GL_RENDERER));
        dmLogInfo("Version: %s", (char *) glGetString(GL_VERSION));
        dmLogInfo("Vendor: %s", (char *) glGetString(GL_VENDOR));

        dmLogInfo("Extensions:");
        for (uint32_t i = 0; i < OpenGLGetNumSupportedExtensions(_context); ++i)
        {
            dmLogInfo("  %s", OpenGLGetSupportedExtension(_context, i));
        }

        dmLogInfo("Context features:");
    #define PRINT_FEATURE_IF_SUPPORTED(feature) \
        if (IsContextFeatureSupported(_context, feature)) \
            dmLogInfo("  %s", #feature);
        PRINT_FEATURE_IF_SUPPORTED(CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
        PRINT_FEATURE_IF_SUPPORTED(CONTEXT_FEATURE_TEXTURE_ARRAY);
        PRINT_FEATURE_IF_SUPPORTED(CONTEXT_FEATURE_COMPUTE_SHADER);
    #undef PRINT_FEATURE_IF_SUPPORTED
    }

    static bool OpenGLInitialize(HContext _context, const ContextParams& params)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;

#if defined (_WIN32)
    #define GET_PROC_ADDRESS_OPTIONAL(function, name, type) \
        function = (type)wglGetProcAddress(name);\
        if (function == 0x0)\
        {\
            function = (type)wglGetProcAddress(name "ARB");\
        }\
        if (function == 0x0)\
        {\
            function = (type)wglGetProcAddress(name "EXT");\
        }

    #define GET_PROC_ADDRESS(function, name, type)\
        GET_PROC_ADDRESS_OPTIONAL(function, name, type) \
        if (function == 0x0)\
        {\
            dmLogError("Could not find gl function '%s'.", name);\
            return false;\
        }

        GET_PROC_ADDRESS(glEnableVertexAttribArray, "glEnableVertexAttribArray", PFNGLVERTEXATTRIBSETPROC);
        GET_PROC_ADDRESS(glDisableVertexAttribArray, "glDisableVertexAttribArray", PFNGLVERTEXATTRIBSETPROC);
        GET_PROC_ADDRESS(glVertexAttribPointer, "glVertexAttribPointer", PFNGLVERTEXATTRIBPTRPROC);
        GET_PROC_ADDRESS(glCompressedTexImage2D, "glCompressedTexImage2D", PFNGLTEXPARAM2DPROC);
        GET_PROC_ADDRESS(glCompressedTexSubImage2D, "glCompressedTexSubImage2D", PFNGLCOMPRTEXSUB2DPROC);
        GET_PROC_ADDRESS(glGenBuffersARB, "glGenBuffers", PFNGLGENBUFFERSPROC);
        GET_PROC_ADDRESS(glDeleteBuffersARB, "glDeleteBuffers", PFNGLDELETEBUFFERSPROC);
        GET_PROC_ADDRESS(glBindBufferARB, "glBindBuffer", PFNGLBINDBUFFERPROC);
        GET_PROC_ADDRESS(glBufferDataARB, "glBufferData", PFNGLBUFFERDATAPROC);
        GET_PROC_ADDRESS(glGenRenderbuffers, "glGenRenderbuffers", PFNGLGENRENDERBUFFERSPROC);
        GET_PROC_ADDRESS(glBindRenderbuffer, "glBindRenderbuffer", PFNGLBINDRENDERBUFFERPROC);
        GET_PROC_ADDRESS(glRenderbufferStorage, "glRenderbufferStorage", PFNGLRENDERBUFFERSTORAGEPROC);
        GET_PROC_ADDRESS(glFramebufferTexture2D, "glFramebufferTexture2D", PFNGLRENDERBUFFERTEXTURE2DPROC);
        GET_PROC_ADDRESS(glFramebufferRenderbuffer, "glFramebufferRenderbuffer", PFNGLFRAMEBUFFERRENDERBUFFERPROC);
        GET_PROC_ADDRESS(glGenFramebuffers, "glGenFramebuffers", PFNGLGENFRAMEBUFFERSPROC);
        GET_PROC_ADDRESS(glBindFramebuffer, "glBindFramebuffer", PFNGLBINDFRAMEBUFFERPROC);
        GET_PROC_ADDRESS(glDeleteFramebuffers, "glDeleteFramebuffers", PFNGLDELETEFRAMEBUFFERSPROC);
        GET_PROC_ADDRESS(glDeleteRenderbuffers, "glDeleteRenderbuffers", PFNGLDELETERENDERBUFFERSPROC);
        GET_PROC_ADDRESS(glBufferSubDataARB, "glBufferSubData", PFNGLBUFFERSUBDATAPROC);
        GET_PROC_ADDRESS(glMapBufferARB, "glMapBuffer", PFNGLMAPBUFFERPROC); // unused
        GET_PROC_ADDRESS(glUnmapBufferARB, "glUnmapBuffer", PFNGLUNMAPBUFFERPROC); // unused
        GET_PROC_ADDRESS(glActiveTexture, "glActiveTexture", PFNGLACTIVETEXTUREPROC);
        GET_PROC_ADDRESS(glCheckFramebufferStatus, "glCheckFramebufferStatus", PFNGLCHECKFRAMEBUFFERSTATUSPROC);
        GET_PROC_ADDRESS(glGetAttribLocation, "glGetAttribLocation", PFNGLGETATTRIBLOCATIONPROC);
        GET_PROC_ADDRESS(glGetActiveAttrib, "glGetActiveAttrib", PFNGLGETACTIVEATTRIBPROC);
        GET_PROC_ADDRESS(glCreateShader, "glCreateShader", PFNGLCREATESHADERPROC);
        GET_PROC_ADDRESS(glShaderSource, "glShaderSource", PFNGLSHADERSOURCEPROC);
        GET_PROC_ADDRESS(glCompileShader, "glCompileShader", PFNGLCOMPILESHADERPROC);
        GET_PROC_ADDRESS(glGetShaderiv, "glGetShaderiv", PFNGLGETSHADERIVPROC);
        GET_PROC_ADDRESS(glGetShaderInfoLog, "glGetShaderInfoLog", PFNGLGETSHADERINFOLOGPROC);
        GET_PROC_ADDRESS(glGetProgramInfoLog, "glGetProgramInfoLog", PFNGLGETPROGRAMINFOLOGPROC);
        GET_PROC_ADDRESS(glDeleteShader, "glDeleteShader", PFNGLDELETESHADERPROC);
        GET_PROC_ADDRESS(glCreateProgram, "glCreateProgram", PFNGLCREATEPROGRAMPROC);
        GET_PROC_ADDRESS(glAttachShader, "glAttachShader", PFNGLATTACHSHADERPROC);
        GET_PROC_ADDRESS(glLinkProgram, "glLinkProgram", PFNGLLINKPROGRAMPROC);
        GET_PROC_ADDRESS(glDeleteProgram, "glDeleteProgram", PFNGLDELETEPROGRAMPROC);
        GET_PROC_ADDRESS(glUseProgram, "glUseProgram", PFNGLUSEPROGRAMPROC);
        GET_PROC_ADDRESS(glGetProgramiv, "glGetProgramiv", PFNGLGETPROGRAMIVPROC);
        GET_PROC_ADDRESS(glGetActiveUniform, "glGetActiveUniform", PFNGLGETACTIVEUNIFORMPROC);
        GET_PROC_ADDRESS(glGetUniformLocation, "glGetUniformLocation", PFNGLGETUNIFORMLOCATIONPROC);
        GET_PROC_ADDRESS(glUniform4fv, "glUniform4fv", PFNGLUNIFORM4FVPROC);
        GET_PROC_ADDRESS(glUniformMatrix4fv, "glUniformMatrix4fv", PFNGLUNIFORMMATRIX4FVPROC);
        GET_PROC_ADDRESS(glUniform1i, "glUniform1i", PFNGLUNIFORM1IPROC);
        GET_PROC_ADDRESS(glStencilOpSeparate, "glStencilOpSeparate", PFNGLSTENCILOPSEPARATEPROC);
        GET_PROC_ADDRESS(glStencilFuncSeparate, "glStencilFuncSeparate", PFNGLSTENCILFUNCSEPARATEPROC);
        GET_PROC_ADDRESS(glBlendFuncSeparate, "glBlendFuncSeparate", PFNGLBLENDFUNCSEPARATEPROC);
        GET_PROC_ADDRESS(glBlendEquationSeparate, "glBlendEquationSeparate", PFNGLBLENDEQUATIONSEPARATEPROC);
        GET_PROC_ADDRESS(glTexSubImage3D, "glTexSubImage3D", PFNGLTEXSUBIMAGE3DPROC);
        GET_PROC_ADDRESS(glTexImage3D, "glTexImage3D", PFNGLTEXIMAGE3DPROC);
        GET_PROC_ADDRESS(glCompressedTexImage3D, "glCompressedTexImage3D", PFNGLCOMPRESSEDTEXIMAGE3DPROC);
        GET_PROC_ADDRESS(glCompressedTexSubImage3D, "glCompressedTexSubImage3D", PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC);

        GET_PROC_ADDRESS_OPTIONAL(glDispatchCompute,      "glDispatchCompute",      PFNGLDISPATCHCOMPUTEPROC);
        GET_PROC_ADDRESS_OPTIONAL(glDrawElementsIndirect, "glDrawElementsIndirect", PFNGLDRAWELEMENTSINDIRECTPROC);
        GET_PROC_ADDRESS_OPTIONAL(glMemoryBarrier,        "glMemoryBarrier",        PFNGLMEMORYBARRIERPROC);
        GET_PROC_ADDRESS_OPTIONAL(glBindImageTexture,     "glBindImageTexture",     PFNGLBINDIMAGETEXTUREPROC);

        GET_PROC_ADDRESS(glBindBufferBase, "glBindBufferBase", PFNGLBINDBUFFERBASEPROC);
        GET_PROC_ADDRESS(glBufferData, "glBufferData", PFNGLBUFFERDATAPROC);
        GET_PROC_ADDRESS(glGetIntegeri_v, "glGetIntegeri_v", PFNGLGETINTEGERI_VPROC);
        GET_PROC_ADDRESS(glGetUniformBlockIndex, "glGetUniformBlockIndex", PFNGLGETUNIFORMBLOCKINDEXPROC);
        GET_PROC_ADDRESS(glGetActiveUniformBlockiv, "glGetActiveUniformBlockiv", PFNGLGETACTIVEUNIFORMBLOCKIVPROC);
        GET_PROC_ADDRESS(glGetActiveUniformsiv, "glGetActiveUniformsiv", PFNGLGETACTIVEUNIFORMSIVPROC);
        GET_PROC_ADDRESS(glGenBuffers, "glGenBuffers", PFNGLGENBUFFERSPROC);
        GET_PROC_ADDRESS(glBindBuffer, "glBindBuffer", PFNGLBINDBUFFERPROC);
        GET_PROC_ADDRESS(glUniformBlockBinding, "glUniformBlockBinding", PFNGLUNIFORMBLOCKBINDINGPROC);

    #if !defined(GL_ES_VERSION_2_0)
        GET_PROC_ADDRESS(glGetStringi,"glGetStringi",PFNGLGETSTRINGIPROC);
        GET_PROC_ADDRESS(glGenVertexArrays, "glGenVertexArrays", PFNGLGENVERTEXARRAYSPROC);
        GET_PROC_ADDRESS(glBindVertexArray, "glBindVertexArray", PFNGLBINDVERTEXARRAYPROC);
        GET_PROC_ADDRESS(glDrawBuffers, "glDrawBuffers", PFNGLDRAWBUFFERSPROC);
        GET_PROC_ADDRESS(glGetFragDataLocation, "glGetFragDataLocation", PFNGLGETFRAGDATALOCATIONPROC);
        GET_PROC_ADDRESS(glBindFragDataLocation, "glBindFragDataLocation", PFNGLBINDFRAGDATALOCATIONPROC);
        GET_PROC_ADDRESS(glDrawArraysInstanced, "glDrawArraysInstanced", PFNGLDRAWARRAYSINSTANCEDPROC);
        GET_PROC_ADDRESS(glDrawElementsInstanced, "glDrawElementsInstanced", PFNGLDRAWELEMENTSINSTANCEDPROC);
        GET_PROC_ADDRESS(glVertexAttribDivisor, "glVertexAttribDivisor", PFNGLVERTEXATTRIBDIVISORPROC);
    #endif

    #undef GET_PROC_ADDRESS
#endif

        context->m_IsGles3Version   = 1; // 0 == gles 2, 1 == gles 3
        context->m_PipelineState    = GetDefaultPipelineState();
        context->m_PipelineStateDirty = context->m_PipelineState;

#if defined(__EMSCRIPTEN__) || defined(__ANDROID__) || defined(DM_GRAPHICS_USE_OPENGLES)
        context->m_IsShaderLanguageGles = 1;

        const char* version = (char *) glGetString(GL_VERSION);
        if (strstr(version, "OpenGL ES 2.") != 0) {
            context->m_IsGles3Version = 0;
        } else {
            context->m_IsGles3Version = 1;
        }
#else
    #if defined(DM_PLATFORM_IOS)
        // iOS
        context->m_IsGles3Version = 1;
        context->m_IsShaderLanguageGles = 1;
    #else
        context->m_IsGles3Version = 1;
        context->m_IsShaderLanguageGles = 0;
    #endif
#endif

#if defined(__EMSCRIPTEN__)
        OpenGLEnableWebGLExtensions();
#endif

    #if !(defined(__EMSCRIPTEN__) || defined(GL_ES_VERSION_2_0))
        GLint n;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        CHECK_GL_ERROR;

        if (n > 0)
        {
            int max_len = 0;
            int cursor = 0;

            for (GLint i = 0; i < n; i++)
            {
                char* ext = (char*) glGetStringi(GL_EXTENSIONS,i);
                max_len += (int) strlen((const char*)ext) + 1; // name + space
            }

            char* extensions_ptr = (char*) malloc(max_len);

            for (GLint i = 0; i < n; i++)
            {
                char* ext = (char*) glGetStringi(GL_EXTENSIONS,i);
                int str_len = (int) strlen((const char*)ext);

                strcpy(extensions_ptr + cursor, ext);

                cursor += str_len;
                extensions_ptr[cursor] = ' ';

                cursor += 1;
            }

            extensions_ptr[max_len-1] = 0;

            const GLubyte* extensions = (const GLubyte*) extensions_ptr;
            StoreExtensions(_context, extensions);
            free(extensions_ptr);
        }
    #else
        const GLubyte* extensions = glGetString(GL_EXTENSIONS);
        assert(extensions);
        StoreExtensions(_context, extensions);
    #endif

    #define DMGRAPHICS_GET_PROC_ADDRESS_EXT(function, name, extension_name, core_name, type, context)\
        if (function == 0x0)\
            function = (type) GetExtProcAddress(name, extension_name, core_name, context);

        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glInvalidateFramebuffer,   "glDiscardFramebuffer", "discard_framebuffer", "glInvalidateFramebuffer", DM_PFNGLINVALIDATEFRAMEBUFFERPROC, _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glDrawBuffers,             "glDrawBuffers",        "draw_buffers",        "glDrawBuffers",           DM_PFNGLDRAWBUFFERSPROC, _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glRenderbufferStorageMultisample, "glRenderbufferStorageMultisample", "framebuffer_multisample", "glRenderbufferStorageMultisample", DM_PFNGLRENDERBUFFERSTORAGEMULTISAMPLEPROC, _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glBlitFramebuffer, "glBlitFramebuffer", "framebuffer_blit", "glBlitFramebuffer", DM_PFNGLBLITFRAMEBUFFERPROC, _context);
    #if defined(__EMSCRIPTEN__)
        // Emscripten links WebGL 2 core functions directly and skips core procedure lookup.
        PFN_glReadBuffer = context->m_IsGles3Version ? glReadBuffer : 0;
        PFN_glFramebufferTextureLayer = context->m_IsGles3Version ? glFramebufferTextureLayer : 0;
    #else
        PFN_glFramebufferTextureLayer = (DM_PFNGLFRAMEBUFFERTEXTURELAYERPROC)dmPlatform::GetProcAddress(_context->m_Window, "glFramebufferTextureLayer");
        const char* read_buffer = context->m_IsGles3Version ? "glReadBuffer" :
                                  OpenGLIsExtensionSupported(_context, "GL_NV_read_buffer") ? "glReadBufferNV" : 0;
        PFN_glReadBuffer = read_buffer ? (DM_PFNGLREADBUFFERPROC) dmPlatform::GetProcAddress(_context->m_Window, read_buffer) : 0;
    #endif
    #ifdef ANDROID
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glTexSubImage3D,           "glTexSubImage3D",           "texture_array",           "glTexSubImage3D",           DM_PFNGLTEXSUBIMAGE3DPROC,           _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glTexImage3D,              "glTexImage3D",              "texture_array",           "glTexImage3D",              DM_PFNGLTEXIMAGE3DPROC,              _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glCompressedTexSubImage3D, "glCompressedTexSubImage3D", "texture_array",           "glCompressedTexSubImage3D", DM_PFNGLCOMPRESSEDTEXSUBIMAGE3DPROC, _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glCompressedTexImage3D,    "glCompressedTexImage3D",    "texture_array",           "glCompressedTexImage3D",    DM_PFNGLCOMPRESSEDTEXIMAGE3DPROC,    _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glDrawArraysInstanced,     "glDrawArraysInstanced",     NULL,                      "glDrawArraysInstanced",     DM_PFNGLDRAWARRAYSINSTANCEDPROC,     _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glDrawElementsInstanced,   "glDrawElementsInstanced",   NULL,                      "glDrawElementsInstanced",   DM_PFNGLDRAWELEMENTSINSTANCEDPROC,   _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(PFN_glVertexAttribDivisor,     "glVertexAttribDivisor",     NULL,                      "glVertexAttribDivisor",     DM_PFNGLVERTEXATTRIBDIVISORPROC,     _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glMemoryBarrier,               "glMemoryBarrier",           "shader_image_load_store", "glMemoryBarrier",           DM_PFNGLMEMORYBARRIERPROC,           _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glBindImageTexture,            "glBindImageTexture",        "shader_image_load_store", "glBindImageTexture",        DM_PFNGLBINDIMAGETEXTUREPROC,        _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glDispatchCompute,             "glDispatchCompute",         "compute_shader",          "glDispatchCompute",         DM_PFNGLDISPATCHCOMPUTEPROC,         _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glDrawElementsIndirect,        "glDrawElementsIndirect",    NULL,                      "glDrawElementsIndirect",    DM_PFNGLDRAWELEMENTSINDIRECTPROC,    _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glBindBufferBase,              "glBindBufferBase",           "",                       "glBindBufferBase",          DM_PFNGLBINDBUFFERBASEPROC,          _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glGetUniformBlockIndex,        "glGetUniformBlockIndex",     "",                       "glGetUniformBlockIndex",    DM_PFNGLGETUNIFORMBLOCKINDEXPROC,    _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glGetActiveUniformBlockiv,     "glGetActiveUniformBlockiv",  "",                       "glGetActiveUniformBlockiv", DM_PFNGLGETACTIVEUNIFORMBLOCKIVPROC, _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glGetActiveUniformsiv,         "glGetActiveUniformsiv",      "",                       "glGetActiveUniformsiv",     DM_PFNGLGETACTIVEUNIFORMSIVPROC,     _context);
        DMGRAPHICS_GET_PROC_ADDRESS_EXT(glUniformBlockBinding,         "glUniformBlockBinding",      "",                       "glUniformBlockBinding",     DM_PFNGLUNIFORMBLOCKBINDINGPROC,     _context);
    #endif

    #undef DMGRAPHICS_GET_PROC_ADDRESS_EXT

        if (OpenGLIsExtensionSupported(_context, "GL_IMG_texture_compression_pvrtc") ||
            OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_pvrtc"))
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_PVRTC_2BPPV1;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_PVRTC_4BPPV1;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1;
        }

        if (OpenGLIsExtensionSupported(_context, "GL_OES_compressed_ETC1_RGB8_texture") ||
            OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_etc") ||
            OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_etc1"))
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
        }

        // https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_ES3_compatibility.txt
        // On desktop GL this mandates acceptance of the ETC2/EAC internalformats.
        bool es3_compatibility = OpenGLIsExtensionSupported(_context, "GL_ARB_ES3_compatibility");

        // ETC2 is a superset of ETC1. If the driver supports ETC2 we upload ETC1 payloads
        // with the GL_COMPRESSED_RGB8_ETC2 internalformat instead of ETC1_RGB8_OES
        // (see GetOpenGLSetTextureParams). Same approach as the Metal/Vulkan/WebGPU adapters.
#if defined(__EMSCRIPTEN__)
        // Never version-based on WebGL: the ETC2 enums are only legal with the extension enabled.
        context->m_RGB8ETC2Support = OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_etc");
#elif defined(__ANDROID__) || defined(DM_GRAPHICS_USE_OPENGLES) || defined(DM_PLATFORM_IOS)
        context->m_RGB8ETC2Support = context->m_IsGles3Version; // ETC2/EAC is core in OpenGL ES 3.0
#else
        context->m_RGB8ETC2Support = es3_compatibility;
#endif

        // https://www.khronos.org/registry/OpenGL/extensions/EXT/EXT_texture_compression_s3tc.txt
        if (OpenGLIsExtensionSupported(_context, "GL_EXT_texture_compression_s3tc") ||
            OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_s3tc"))
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_BC1; // DXT1
            // We'll use BC3 for this
            //context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC2; // DXT3
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC3; // DXT5
        }

        // Adapter API version
        {
            GLint gl_major = 0, gl_minor = 0;
            glGetIntegerv(DMGRAPHICS_MAJOR_VERSION, &gl_major);
            CLEAR_GL_ERROR;
            glGetIntegerv(DMGRAPHICS_MINOR_VERSION, &gl_minor);
            CLEAR_GL_ERROR;
            context->m_BaseContext.m_AdapterVersionMajor = (uint16_t)gl_major;
            context->m_BaseContext.m_AdapterVersionMinor = (uint16_t)gl_minor;
        }

        LoadIndexedScissorFunctions(_context);

        // RGTC is core in desktop OpenGL 3.0+, even if the extension is not listed.
        bool rgtc_core = !context->m_IsShaderLanguageGles && context->m_BaseContext.m_AdapterVersionMajor >= 3;
        // https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_texture_compression_rgtc.txt
        if (rgtc_core || OpenGLIsExtensionSupported(_context, "GL_ARB_texture_compression_rgtc") ||
            OpenGLIsExtensionSupported(_context, "GL_EXT_texture_compression_rgtc") ||
            OpenGLIsExtensionSupported(_context, "EXT_texture_compression_rgtc"))
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R_BC4;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG_BC5;
        }

        // https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_texture_compression_bptc.txt
        if (OpenGLIsExtensionSupported(_context, "GL_ARB_texture_compression_bptc") ||
            OpenGLIsExtensionSupported(_context, "GL_EXT_texture_compression_bptc") ||
            OpenGLIsExtensionSupported(_context, "EXT_texture_compression_bptc") )
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_BC7;
        }

        if (es3_compatibility)
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA_ETC2;
        }

        // https://www.khronos.org/registry/OpenGL/extensions/ARB/ARB_ES3_compatibility.txt
        bool astc_supported = OpenGLIsExtensionSupported(_context, "GL_KHR_texture_compression_astc_ldr") ||
                              OpenGLIsExtensionSupported(_context, "GL_OES_texture_compression_astc") ||
                              OpenGLIsExtensionSupported(_context, "OES_texture_compression_astc") ||
                              OpenGLIsExtensionSupported(_context, "WEBGL_compressed_texture_astc");
        bool astc_array_textures_supported = true;

        // Check if we're using a recent enough OpenGL version
        if (context->m_IsGles3Version)
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB16F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB32F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA16F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R16F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG16F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R32F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RG32F;
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_R32UI;

            context->m_InstancingSupport = 1;

        #ifdef ANDROID
            context->m_InstancingSupport &= PFN_glDrawArraysInstanced   != 0;
            context->m_InstancingSupport &= PFN_glDrawElementsInstanced != 0;
            context->m_InstancingSupport &= PFN_glVertexAttribDivisor   != 0;
        #endif
        }
        else
        {
            // https://registry.khronos.org/OpenGL/extensions/EXT/EXT_color_buffer_half_float.txt
            if (OpenGLIsExtensionSupported(_context, "EXT_color_buffer_half_float"))
            {
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB16F;
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA16F;
            }

            // https://registry.khronos.org/webgl/extensions/WEBGL_color_buffer_float/
            if (OpenGLIsExtensionSupported(_context, "WEBGL_color_buffer_float"))
            {
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB32F;
                context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGBA32F;
            }

            // https://registry.khronos.org/webgl/extensions/ANGLE_instanced_arrays/
            if (OpenGLIsExtensionSupported(_context, "ANGLE_instanced_arrays"))
            {
                context->m_InstancingSupport = 1;
            }
        }

        // GL_NUM_COMPRESSED_TEXTURE_FORMATS is deprecated in newer OpenGL Versions
        GLint iNumCompressedFormats = 0;
        glGetIntegerv(GL_NUM_COMPRESSED_TEXTURE_FORMATS, &iNumCompressedFormats);
        if (iNumCompressedFormats > 0)
        {
            GLint *pCompressedFormats = new GLint[iNumCompressedFormats];
            glGetIntegerv(GL_COMPRESSED_TEXTURE_FORMATS, pCompressedFormats);
            for (int i = 0; i < iNumCompressedFormats; i++)
            {
                // If 4x4 is supported, all ASTC formats should be supported.
                if (pCompressedFormats[i] == DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR)
                {
                    astc_supported = true;
                }
                else if (pCompressedFormats[i] == DMGRAPHICS_TEXTURE_FORMAT_RGB8_ETC2)
                {
                    context->m_RGB8ETC2Support = 1;
                }
                else
                {
                    switch (pCompressedFormats[i])
                    {
                        #define CASE(_NAME1,_NAME2) case _NAME1 : context->m_BaseContext.m_TextureFormatSupport |= 1ULL << _NAME2; break;
                        CASE(DMGRAPHICS_TEXTURE_FORMAT_RGBA8_ETC2_EAC, TEXTURE_FORMAT_RGBA_ETC2);
                        CASE(DMGRAPHICS_TEXTURE_FORMAT_R11_EAC, TEXTURE_FORMAT_R_ETC2);
                        CASE(DMGRAPHICS_TEXTURE_FORMAT_RG11_EAC, TEXTURE_FORMAT_RG_ETC2);
                        #undef CASE
                    default: break;
                    }
                }
            }
            #if defined (__EMSCRIPTEN__)
            // Workaround for some old phones which don't work with ASTC in glCompressedTexImage3D
            // see https://github.com/defold/defold/issues/8030
            // and https://github.com/defold/defold/issues/11009
            if (context->m_IsGles3Version && astc_supported)
            {
                astc_array_textures_supported = OpenGLValidateASTCArraySupport();
            }
            #endif
            delete[] pCompressedFormats;
        }

        // An ETC2 capable driver can consume ETC1 payloads as-is, so advertise ETC1 as a
        // supported format even when GL_OES_compressed_ETC1_RGB8_texture is missing. Without
        // this the texture profile picker (GetSupportedCompressionFormatForType) never selects
        // ETC1 on such drivers and RGB textures fall all the way back to uncompressed.
        // The upload itself uses the RGB8_ETC2 internalformat, see GetOpenGLSetTextureParams.
        // The Vulkan and Metal adapters key ETC1 support off ETC2 capability in the same way.
        if (context->m_RGB8ETC2Support)
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
        }

    #if defined(ANDROID)
        if (astc_supported)
        {
            // The issue is that the Android Emulator may report support, but not actually support it
            // So we do a quick verification
            // (https://github.com/defold/defold/issues/12511)
            astc_supported = OpenGLValidateASTCSupport();
        }
    #endif

        if (astc_supported)
        {
            context->m_ASTCSupport = 1;
            context->m_ASTCArrayTextureSupport = astc_array_textures_supported;
            SetContextASTCTextureFormatsSupported(&context->m_BaseContext);
        }

#if defined (__EMSCRIPTEN__)
        // webgl GL_DEPTH_STENCIL_ATTACHMENT for stenciling and GL_DEPTH_COMPONENT16 for depth only by specifications, even though it reports 24-bit depth and no packed depth stencil extensions.
        context->m_PackedDepthStencilSupport = 1;
        context->m_DepthBufferBits = 16;
#else

    #if defined(__MACH__)
        context->m_PackedDepthStencilSupport = 1;
    #endif

        // Packed depth/stencil is part of the OpenGL ES 3.0 core API, so an ES 3
        // driver is not required to advertise either of the legacy extensions.
        if (context->m_IsGles3Version ||
            OpenGLIsExtensionSupported(_context, "GL_OES_packed_depth_stencil") ||
            OpenGLIsExtensionSupported(_context, "GL_EXT_packed_depth_stencil"))
        {
            context->m_PackedDepthStencilSupport = 1;
        }
        GLint depth_buffer_bits;
        glGetIntegerv( GL_DEPTH_BITS, &depth_buffer_bits );
        if (GL_INVALID_ENUM == glGetError())
        {
            depth_buffer_bits = 24;
        }

        context->m_DepthBufferBits = (uint32_t) depth_buffer_bits;
#endif

        GLint gl_max_texture_size = 1024;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &gl_max_texture_size);
        context->m_MaxTextureSize = gl_max_texture_size;
        CLEAR_GL_ERROR;

#if defined(DM_PLATFORM_IOS) || defined(ANDROID)
        // Hardcoded values for iOS and Android for now. The value is a hint, max number of vertices will still work with performance penalty
        // The below seems to be the reported sweet spot for modern or semi-modern hardware
        context->m_MaxElementVertices = 1024*1024;
#else
        // We don't accept values lower than 65k. It's a trade-off on drawcalls vs bufferdata upload
        GLint gl_max_elem_verts = 65536;
        bool legacy = context->m_IsGles3Version == 0;
        if (!legacy) {
            glGetIntegerv(GL_MAX_ELEMENTS_VERTICES, &gl_max_elem_verts);
        }
        context->m_MaxElementVertices = dmMath::Max(65536, gl_max_elem_verts);
        CLEAR_GL_ERROR;

        GLint gl_max_elem_indices = 65536;
        if (!legacy) {
            glGetIntegerv(GL_MAX_ELEMENTS_INDICES, &gl_max_elem_indices);
        }
        CLEAR_GL_ERROR;
#endif

        if (OpenGLIsExtensionSupported(_context, "GL_OES_compressed_ETC1_RGB8_texture"))
        {
            context->m_BaseContext.m_TextureFormatSupport |= 1ULL << TEXTURE_FORMAT_RGB_ETC1;
        }

        if (OpenGLIsExtensionSupported(_context, "GL_EXT_texture_filter_anisotropic"))
        {
            context->m_AnisotropySupport = 1;
            glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &context->m_MaxAnisotropy);
        }

        if (context->m_IsGles3Version || OpenGLIsExtensionSupported(_context, "GL_EXT_texture_array"))
        {
            context->m_TextureArraySupport         = 1;
            context->m_MultiTargetRenderingSupport = 1;

        #ifdef ANDROID
            context->m_TextureArraySupport &= PFN_glTexSubImage3D           != 0;
            context->m_TextureArraySupport &= PFN_glTexImage3D              != 0;
            context->m_TextureArraySupport &= PFN_glCompressedTexSubImage3D != 0;
            context->m_TextureArraySupport &= PFN_glCompressedTexImage3D    != 0;
        #endif

            // 3D Textures uses the same functions as array textures
            context->m_3DTextureSupport = context->m_TextureArraySupport;
        }

#if defined(__ANDROID__) || defined(__arm__) || defined(__arm64__) || defined(__EMSCRIPTEN__) || defined(DM_GRAPHICS_USE_OPENGLES)
        if (OpenGLIsExtensionSupported(_context, "GL_OES_element_index_uint") ||
            OpenGLIsExtensionSupported(_context, "OES_element_index_uint"))
        {
            context->m_IndexBufferFormatSupport |= 1 << INDEXBUFFER_FORMAT_32;
        }

    #if !defined(__EMSCRIPTEN__)
        // Note: This is enabled automatically for WebGL2, and the defined value is not available **at all** on WebGL1,
        //       so if we don't want to do crazy workarounds for WebGL let's just ignore it and move on.
        if (!context->m_IsGles3Version && OpenGLIsExtensionSupported(_context, "GL_ARB_seamless_cube_map"))
        {
            glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
            CLEAR_GL_ERROR;
        }
    #endif
#else
        context->m_IndexBufferFormatSupport |= 1 << INDEXBUFFER_FORMAT_32;

        glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
        CLEAR_GL_ERROR;
#endif

    #ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
        const uint32_t major = context->m_BaseContext.m_AdapterVersionMajor;
        const uint32_t minor = context->m_BaseContext.m_AdapterVersionMinor;
        const bool compute_version = context->m_IsShaderLanguageGles ? (major > 3 || (major == 3 && minor >= 1))
                                                                    : (major > 4 || (major == 4 && minor >= 3));
        context->m_ComputeSupport = compute_version && glDispatchCompute && glMemoryBarrier && glBindImageTexture;
        context->m_StorageBufferSupport = compute_version && glBindBufferBase && glMemoryBarrier;
        if (context->m_ComputeSupport && context->m_StorageBufferSupport && context->m_InstancingSupport && glDrawElementsIndirect)
        {
            SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INDIRECT_DRAW);
        }
    #endif

        // GL_MIN/GL_MAX blend equations are core in GLES3+ and desktop GL.
        // On GLES2/WebGL1 they require EXT_blend_minmax.
        if (context->m_IsGles3Version)
        {
            context->m_BlendEquationMinMaxSupport = 1;
        }
        else if (OpenGLIsExtensionSupported(_context, "GL_EXT_blend_minmax") ||
                 OpenGLIsExtensionSupported(_context, "EXT_blend_minmax"))
        {
            context->m_BlendEquationMinMaxSupport = 1;
        }

        // Populate the shared GraphicsContextLimits from runtime GL queries.
        // Defaults below describe unsupported or unavailable limits for older GL/GLES profiles.
        {
            GraphicsContextLimits& limits = context->m_BaseContext.m_Limits;
            memset(&limits, 0, sizeof(limits));

            limits.m_MaxTextureSize2D     = (uint32_t) gl_max_texture_size;
            limits.m_MaxFramebufferWidth  = (uint32_t) gl_max_texture_size;
            limits.m_MaxFramebufferHeight = (uint32_t) gl_max_texture_size;
            limits.m_MaxColorAttachments  = 1;

            // GL_MAX_TEXTURE_IMAGE_UNITS is the closest match for both
            // "samplers per stage" and "sampled textures per stage" in GL —
            // there's no separate count for samplers vs. sampled textures
            // until ARB_separate_shader_objects-era APIs.
            limits.m_MaxSamplersPerStage = (uint32_t) OpenGLGetInteger(GL_MAX_TEXTURE_IMAGE_UNITS);
            limits.m_MaxTexturesPerStage = limits.m_MaxSamplersPerStage;
            limits.m_MaxVertexAttributes = (uint32_t) OpenGLGetInteger(GL_MAX_VERTEX_ATTRIBS);
            limits.m_MaxVertexBuffers    = limits.m_MaxVertexAttributes;

        #ifdef GL_MAX_3D_TEXTURE_SIZE
            if (context->m_3DTextureSupport)
            {
                limits.m_MaxTextureSize3D = (uint32_t) OpenGLGetInteger(GL_MAX_3D_TEXTURE_SIZE);
            }
        #endif

        #ifdef GL_MAX_CUBE_MAP_TEXTURE_SIZE
            limits.m_MaxTextureSizeCube = (uint32_t) OpenGLGetInteger(GL_MAX_CUBE_MAP_TEXTURE_SIZE);
        #endif

        #ifdef GL_MAX_ARRAY_TEXTURE_LAYERS
            if (context->m_TextureArraySupport)
            {
                limits.m_MaxTextureArrayLayers = (uint32_t) OpenGLGetInteger(GL_MAX_ARRAY_TEXTURE_LAYERS);
            }
        #endif

        #ifdef GL_MAX_VIEWPORT_DIMS
            {
                GLint dims[2] = { 0, 0 };
                glGetIntegerv(GL_MAX_VIEWPORT_DIMS, dims); CLEAR_GL_ERROR;
                limits.m_MaxFramebufferWidth  = (uint32_t) dims[0];
                limits.m_MaxFramebufferHeight = (uint32_t) dims[1];
            }
        #endif

        #ifdef GL_MAX_COLOR_ATTACHMENTS
            limits.m_MaxColorAttachments = (uint32_t) OpenGLGetInteger(GL_MAX_COLOR_ATTACHMENTS);
        #endif

            // GL has no separate "max vertex buffer bindings" before
            // GL 4.3 (GL_MAX_VERTEX_ATTRIB_BINDINGS); fall back to attrib count.
            // Emscripten headers expose the define, but WebGL getParameter() support
            // is not portable here and may report INVALID_ENUM, so keep the fallback.
        #if defined(GL_MAX_VERTEX_ATTRIB_BINDINGS) && !defined(__EMSCRIPTEN__)
            GLint max_vertex_attrib_bindings = OpenGLGetInteger(GL_MAX_VERTEX_ATTRIB_BINDINGS);
            if (max_vertex_attrib_bindings > 0)
            {
                limits.m_MaxVertexBuffers = (uint32_t) max_vertex_attrib_bindings;
            }
        #endif

        #if defined(GL_MAX_COMPUTE_WORK_GROUP_SIZE) && defined(DM_HAVE_OPENGL_COMPUTE_SUPPORT)
            if (context->m_ComputeSupport)
            {
                limits.m_MaxComputeWorkgroupSizeX = (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 0);
                limits.m_MaxComputeWorkgroupSizeY = (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 1);
                limits.m_MaxComputeWorkgroupSizeZ = (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_WORK_GROUP_SIZE, 2);

                limits.m_MaxComputeWorkgroupInvocations = (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS);
                limits.m_MaxComputeSharedMemorySize = (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_SHARED_MEMORY_SIZE);
            }
        #endif

        #ifdef GL_MAX_UNIFORM_BLOCK_SIZE
            limits.m_MaxUniformBufferRange = (uint64_t) OpenGLGetInteger(GL_MAX_UNIFORM_BLOCK_SIZE);
        #endif

        #ifdef GL_MAX_SHADER_STORAGE_BLOCK_SIZE
            if (context->m_StorageBufferSupport)
            {
                // GL_MAX_SHADER_STORAGE_BLOCK_SIZE is reported as a signed GLint64
                // in spec — but glGetIntegerv truncates. Drivers commonly clamp
                // anyway; revisit with glGetInteger64v if the truncation hurts.
                limits.m_MaxStorageBufferRange = (uint64_t)(uint32_t) OpenGLGetInteger(GL_MAX_SHADER_STORAGE_BLOCK_SIZE);
            }
        #endif

        #ifdef GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS
            if (context->m_StorageBufferSupport)
            {
                limits.m_MaxStorageBuffersPerStage = (uint32_t) OpenGLGetInteger(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS);
            }
        #endif
        }

        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BACKBUFFER_READBACK);
        if (context->m_MultiTargetRenderingSupport)      SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_MULTI_TARGET_RENDERING);
        if (context->m_TextureArraySupport)              SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_TEXTURE_ARRAY);
        if (context->m_ComputeSupport)                   SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_COMPUTE_SHADER);
        if (context->m_StorageBufferSupport)             SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_STORAGE_BUFFER);
        if (context->m_IsGles3Version)
        {
            SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_UNIFORM_BUFFER);
        }
        if (context->m_InstancingSupport)                SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_INSTANCING);
        if (context->m_3DTextureSupport)                 SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_3D_TEXTURES);
        if (context->m_ASTCArrayTextureSupport)          SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_ASTC_ARRAY_TEXTURES);
        if (context->m_BlendEquationMinMaxSupport)       SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX);
    #if !defined(__EMSCRIPTEN__)
        // Native OpenGL allows BC (S3TC/RGTC/BPTC) uploads to array/3D targets; WebGL2 forbids them.
        // (Gated further by IsTextureFormatSupported, so this is a no-op where BC isn't supported.)
        SetContextFeatureSupported(&context->m_BaseContext, CONTEXT_FEATURE_BC_ARRAY_TEXTURES);
    #endif

        if (context->m_BaseContext.m_PrintDeviceInfo)
        {
            OpenGLPrintDeviceInfo(_context);
        }

        context->m_AsyncProcessingSupport = dmThread::PlatformHasThreadSupport() && dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_AUX_CONTEXT);
        if (context->m_AsyncProcessingSupport)
        {
            RunAuxContextJob(context, AUX_CONTEXT_ACQUIRE);

            InitializeSetTextureAsyncState(context->m_SetTextureAsyncState);

            context->m_GLHandlesData.m_Mutex = dmMutex::New();
            context->m_BaseContext.m_AssetHandleContainerMutex = dmMutex::New();

            if (context->m_JobContext == 0x0)
            {
                dmLogError("AsyncInitialize: Platform has async support but no job thread. Fallback to single thread processing.");
                context->m_AsyncProcessingSupport = 0;
            }
            else if(!ValidateAsyncJobProcessing(_context))
            {
                dmLogDebug("AsyncInitialize: Failed to verify async job processing. Fallback to single thread processing.");
                context->m_AsyncProcessingSupport = 0;
            }

            if (!context->m_AsyncProcessingSupport)
            {
                RunAuxContextJob(context, AUX_CONTEXT_RELEASE);
                dmMutex::Delete(context->m_GLHandlesData.m_Mutex);
                context->m_GLHandlesData.m_Mutex = 0;

                dmMutex::Delete(context->m_BaseContext.m_AssetHandleContainerMutex);
                context->m_BaseContext.m_AssetHandleContainerMutex = 0;
            }
        }

        context->m_GlobalVAO = AddNewGLHandle(context, 0);
        EnsureGLVertexArray(context, context->m_GlobalVAO);

        SetSwapInterval(_context, params.m_SwapInterval);

        return true;
    }

    static HWindow OpenGLGetWindow(HContext _context)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_BaseContext.m_Window;
    }

    static void AsyncCompleteCallback(HJobContext, HJob, JobSystemStatus, void*, void*, int);

    static bool IsTextureUpload(const Job* job, void*)
    {
        // The single active GL context uses the job context field for the caller's callback.
        return job->m_Callback == AsyncCompleteCallback;
    }

    static void OpenGLCloseWindow(HContext _context)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            if (dmAtomicStore32(&context->m_DeleteContextRequested, 1))
            {
                return;
            }
        }

        // An upload callback can call DeleteContext while this close is in progress.
        dmAtomicIncrement32(&context->m_References);
        dmPlatform::SetWindowWillCloseCallback(context->m_BaseContext.m_Window, {});
        if (context->m_AsyncProcessingSupport)
        {
            // The single worker queues all upload completions before this marker.
            // Deliver them while the textures are live, leaving unrelated jobs queued.
            RunAuxContextJob(context, AUX_CONTEXT_WAIT_FOR_UPLOADS);
            JobSystemDispatchCompleted(context->m_JobContext, IsTextureUpload, 0);
        }

        RunAuxContextJob(context, AUX_CONTEXT_RELEASE);
        context->m_BaseContext.m_Width = 0;
        context->m_BaseContext.m_Height = 0;
        context->m_Extensions.SetSize(0);
        free(context->m_ExtensionsString);
        context->m_ExtensionsString = 0;
        ReleaseOpenGLContext(context);
    }

    static void OpenGLRunApplicationLoop(void* user_data, WindowStepMethod step_method, WindowIsRunning is_running)
    {
        #ifdef __EMSCRIPTEN__
        while (0 != is_running(user_data))
        {
            // N.B. Beyond the first test, the above statement is essentially formal since set_main_loop will throw an exception.
            emscripten_set_main_loop_arg(step_method, user_data, 0, 1);
        }
        #else
        while (0 != is_running(user_data))
        {
            step_method(user_data);
        }
        #endif
    }

    static PipelineState OpenGLGetPipelineState(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_PipelineStateDirty;
    }

    static uint32_t OpenGLGetDisplayDpi(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        return 0;
    }

    static void OpenGLSetWindowSize(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            context->m_BaseContext.m_Width  = width;
            context->m_BaseContext.m_Height = height;
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void OpenGLResizeWindow(HContext _context, uint32_t width, uint32_t height)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        if (dmPlatform::GetWindowStateParam(context->m_BaseContext.m_Window, WINDOW_STATE_OPENED))
        {
            dmPlatform::SetWindowSize(context->m_BaseContext.m_Window, width, height);
        }
    }

    static void OpenGLClear(HContext _context, uint32_t flags, uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha, float depth, uint32_t stencil)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        DM_PROFILE(__FUNCTION__);

        ApplyPipelineState(context);

        float r = ((float)red)/255.0f;
        float g = ((float)green)/255.0f;
        float b = ((float)blue)/255.0f;
        float a = ((float)alpha)/255.0f;
        glClearColor(r, g, b, a);
        CHECK_GL_ERROR;

        glClearDepth(depth);
        CHECK_GL_ERROR;

        glClearStencil(stencil);
        CHECK_GL_ERROR;

        GLbitfield gl_flags = (flags & BUFFER_TYPE_COLOR0_BIT)  ? GL_COLOR_BUFFER_BIT   : 0;
        gl_flags           |= (flags & BUFFER_TYPE_DEPTH_BIT)   ? GL_DEPTH_BUFFER_BIT   : 0;
        gl_flags           |= (flags & BUFFER_TYPE_STENCIL_BIT) ? GL_STENCIL_BUFFER_BIT : 0;

        glClear(gl_flags);
        CHECK_GL_ERROR
    }

    static void OpenGLBeginFrame(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
#if defined(ANDROID)
        dmPlatform::AndroidBeginFrame(context->m_BaseContext.m_Window);
#endif
        if (context->m_CurrentRenderTarget)
        {
            OpenGLSetRenderTarget(_context, 0, RenderTargetBindingParams());
        }
        else
        {
            glBindFramebuffer(GL_FRAMEBUFFER, dmPlatform::OpenGLGetDefaultFramebufferId());
        }
    }

    static void OpenGLFlip(HContext _context)
    {
        DM_PROFILE(__FUNCTION__);
        OpenGLContext* context = (OpenGLContext*) _context;
        // Resolve and discard offscreen attachments before the window system can rebind the framebuffer.
        if (context->m_CurrentRenderTarget)
        {
            OpenGLSetRenderTarget(_context, 0, RenderTargetBindingParams());
        }

        PostDeleteTextures(context, false);
        dmPlatform::SwapBuffers(context->m_BaseContext.m_Window);
        CHECK_GL_ERROR;
    }

    static inline GLenum GetOpenGLBufferUsage(BufferUsage buffer_usage)
    {
        switch (buffer_usage)
        {
            case BUFFER_USAGE_STREAM_DRAW:
            #if !defined (GL_ARB_vertex_buffer_object)
                return 0x88E0;
            #else
                return GL_STREAM_DRAW;
            #endif
            case BUFFER_USAGE_DYNAMIC_DRAW:
            #if !defined (GL_ARB_vertex_buffer_object)
                return 0x88E4;
            #else
                return GL_DYNAMIC_DRAW;
            #endif
            case BUFFER_USAGE_STATIC_DRAW:
            #if !defined (GL_ARB_vertex_buffer_object)
                return 0x88E8;
            #else
                return GL_STATIC_DRAW;
            #endif
            default:
                assert(0 && "Unsupported buffer usage");
                return 0;
        }
    }

    static HUniformBuffer OpenGLNewUniformBuffer(HContext _context, UniformBufferLayout layout, uint32_t size)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        if (!context->m_IsGles3Version)
        {
            dmLogWarning("Uniform buffers are not supported on this OpenGL version.");
            return 0;
        }

        OpenGLUniformBuffer* ubo = new OpenGLUniformBuffer();
        ubo->m_BaseUniformBuffer.m_Layout       = layout;
        ubo->m_BaseUniformBuffer.m_Size         = size;
        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
        ubo->m_Data                             = (uint8_t*) calloc(size, 1);
        ubo->m_Id                               = AddNewGLHandle(context, 0);

        EnsureGLUniformBuffer(context, ubo);
        CHECK_GL_ERROR;

        return (HUniformBuffer) ubo;
    }

    static void OpenGLSetUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t offset, uint32_t size, const void* data)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        OpenGLUniformBuffer* ubo = (OpenGLUniformBuffer*) uniform_buffer;
        assert(offset + size <= ubo->m_BaseUniformBuffer.m_Size);

        if (data)
        {
            memcpy(ubo->m_Data + offset, data, size);
        }
        else
        {
            memset(ubo->m_Data + offset, 0, size);
        }

        // A regenerated buffer is filled with the whole content, this write included
        if (GetGLHandle(context, ubo->m_Id) == 0)
        {
            EnsureGLUniformBuffer(context, ubo);
            return;
        }

        glBindBuffer(GL_UNIFORM_BUFFER, GetGLHandle(context, ubo->m_Id));
        if (size < ubo->m_BaseUniformBuffer.m_Size)
        {
            glBufferSubDataARB(GL_UNIFORM_BUFFER, offset, size, ubo->m_Data + offset);
            CHECK_GL_ERROR;
        }
        else
        {
            glBufferData(GL_UNIFORM_BUFFER, size, ubo->m_Data, GL_STATIC_DRAW);
        }
        glBindBuffer(GL_UNIFORM_BUFFER, 0);
    }

    static void OpenGLDisableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        OpenGLUniformBuffer* ubo = (OpenGLUniformBuffer*) uniform_buffer;

        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentUniformBuffers[set][binding] == ubo)
                {
                    context->m_CurrentUniformBuffers[set][binding] = 0;
                }
            }
        }

        ubo->m_BaseUniformBuffer.m_BoundSet     = UNUSED_BINDING_OR_SET;
        ubo->m_BaseUniformBuffer.m_BoundBinding = UNUSED_BINDING_OR_SET;
    }

    static void OpenGLEnableUniformBuffer(HContext _context, HUniformBuffer uniform_buffer, uint32_t binding, uint32_t set)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        OpenGLUniformBuffer* ubo = (OpenGLUniformBuffer*) uniform_buffer;

        if (ubo)
        {
            ubo->m_BaseUniformBuffer.m_BoundBinding = binding;
            ubo->m_BaseUniformBuffer.m_BoundSet     = set;
        }

        context->m_CurrentUniformBuffers[set][binding] = ubo;
    }

#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
    static HUniformBuffer OpenGLGetBoundUniformBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return (HUniformBuffer) context->m_CurrentUniformBuffers[set][binding];
    }
#endif

    static void OpenGLDeleteUniformBuffer(HContext _context, HUniformBuffer uniform_buffer)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLUniformBuffer* ubo = (OpenGLUniformBuffer*) uniform_buffer;

        OpenGLDisableUniformBuffer(_context, uniform_buffer);
        GLuint handle = GetGLHandle(context, ubo->m_Id);
        glDeleteBuffersARB(1, &handle);
        CleanupGLHandle(context, ubo->m_Id);
        free(ubo->m_Data);
        delete ubo;
    }

#if defined(GL_SHADER_STORAGE_BUFFER)
    // Storage buffers have no resource to reload them from, so on Android the content uploaded from the
    // CPU is kept, to fill a buffer regenerated after a lost context. Other platforms don't keep the copy,
    // and a regenerated buffer is empty there. Content written by shaders is not read back.
    static void KeepStorageBufferData(OpenGLStorageBuffer* buffer, uint32_t offset, uint32_t size, const void* data, bool replace)
    {
    #if defined(ANDROID)
        if (replace)
        {
            buffer->m_Data = (uint8_t*) realloc(buffer->m_Data, size);
        }

        if (data)
        {
            memcpy(buffer->m_Data + offset, data, size);
        }
        else
        {
            memset(buffer->m_Data + offset, 0, size);
        }

    #else
        (void) buffer;
        (void) offset;
        (void) size;
        (void) data;
        (void) replace;
    #endif
    }

    // Returns 0 while the context is still lost
    static GLuint EnsureGLStorageBuffer(OpenGLContext* context, OpenGLStorageBuffer* buffer)
    {
        GLuint handle = GetGLHandle(context, buffer->m_Buffer.m_Id);
        if (handle == 0)
        {
            glGenBuffersARB(1, &handle);
            if (handle != 0)
            {
                SetGLHandle(context, buffer->m_Buffer.m_Id, handle);
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, handle);
                glBufferData(GL_SHADER_STORAGE_BUFFER, buffer->m_Buffer.m_Base.m_Size, buffer->m_Data, GetOpenGLBufferUsage(buffer->m_Usage));
                glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
            }
        }

        return handle;
    }

#endif

    static HStorageBuffer OpenGLNewStorageBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
    #if defined(GL_SHADER_STORAGE_BUFFER)
        OpenGLContext* context = (OpenGLContext*) _context;
        GLuint handle = 0;
        OpenGLClearGLError();
        glGenBuffersARB(1, &handle);
        if (handle)
        {
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, handle);
            glBufferData(GL_SHADER_STORAGE_BUFFER, size, data, GetOpenGLBufferUsage(buffer_usage));
            glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        }

        GLenum error = glGetError();
        // A buffer created on a lost context is allocated when it is first used after the restore
        const bool lost = context->m_BaseContext.m_ContextLost || IsNativeContextLost();
        if (!lost && (!handle || error != GL_NO_ERROR))
        {
            dmLogOnceWarning("Failed to allocate OpenGL storage buffer (%u bytes): %s.",
                             size, handle ? GetGLErrorLiteral(error) : "no buffer handle");
            if (handle)
            {
                glDeleteBuffersARB(1, &handle);
            }

            return 0;
        }

        OpenGLStorageBuffer* storage_buffer = new OpenGLStorageBuffer();
        storage_buffer->m_Buffer.m_Base.m_Size = size;
        storage_buffer->m_Buffer.m_Id = AddNewGLHandle(context, handle);
        storage_buffer->m_Usage = buffer_usage;
        KeepStorageBufferData(storage_buffer, 0, size, data, true);
        return (HStorageBuffer) storage_buffer;
    #else
        (void) _context;
        (void) size;
        (void) data;
        (void) buffer_usage;
        return 0;
    #endif
    }

    static void OpenGLDisableStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLStorageBuffer* buffer = (OpenGLStorageBuffer*) storage_buffer;
        for (uint32_t set = 0; set < MAX_SET_COUNT; ++set)
        {
            for (uint32_t binding = 0; binding < MAX_BINDINGS_PER_SET_COUNT; ++binding)
            {
                if (context->m_CurrentStorageBuffers[set][binding] == buffer)
                {
                    context->m_CurrentStorageBuffers[set][binding] = 0;
                }
            }
        }
    }

    static void OpenGLDeleteStorageBuffer(HContext _context, HStorageBuffer storage_buffer)
    {
        if (!storage_buffer)
        {
            return;
        }

        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLStorageBuffer* buffer = (OpenGLStorageBuffer*) storage_buffer;
        OpenGLDisableStorageBuffer(_context, storage_buffer);

        GLuint handle = GetGLHandle(context, buffer->m_Buffer.m_Id);
        glDeleteBuffersARB(1, &handle);
        CleanupGLHandle(context, buffer->m_Buffer.m_Id);
        free(buffer->m_Data);
        delete buffer;
    }

    static void OpenGLSetStorageBufferData(HContext _context, HStorageBuffer storage_buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
    #if defined(GL_SHADER_STORAGE_BUFFER) && defined(DM_HAVE_OPENGL_COMPUTE_SUPPORT)
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLStorageBuffer* buffer = (OpenGLStorageBuffer*) storage_buffer;
        buffer->m_Buffer.m_Base.m_Size = size;
        buffer->m_Usage = buffer_usage;
        KeepStorageBufferData(buffer, 0, size, data, true);

        if (context->m_StorageBufferUpdateBarrierPending)
        {
            glMemoryBarrier(DMGRAPHICS_BARRIER_BIT_BUFFER_UPDATE);
            context->m_StorageBufferUpdateBarrierPending = 0;
        }

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, EnsureGLStorageBuffer(context, buffer));
        glBufferData(GL_SHADER_STORAGE_BUFFER, size, data, GetOpenGLBufferUsage(buffer_usage));
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        CHECK_GL_ERROR;
    #else
        (void) _context;
        (void) storage_buffer;
        (void) size;
        (void) data;
        (void) buffer_usage;
    #endif
    }

    static void OpenGLSetStorageBufferSubData(HContext _context, HStorageBuffer storage_buffer, uint32_t offset, uint32_t size, const void* data)
    {
    #if defined(GL_SHADER_STORAGE_BUFFER) && defined(DM_HAVE_OPENGL_COMPUTE_SUPPORT)
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLStorageBuffer* buffer = (OpenGLStorageBuffer*) storage_buffer;
        assert(offset + size <= buffer->m_Buffer.m_Base.m_Size);
        KeepStorageBufferData(buffer, offset, size, data, false);

        if (context->m_StorageBufferUpdateBarrierPending)
        {
            glMemoryBarrier(DMGRAPHICS_BARRIER_BIT_BUFFER_UPDATE);
            context->m_StorageBufferUpdateBarrierPending = 0;
        }

        glBindBuffer(GL_SHADER_STORAGE_BUFFER, EnsureGLStorageBuffer(context, buffer));
        glBufferSubDataARB(GL_SHADER_STORAGE_BUFFER, offset, size, data);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        CHECK_GL_ERROR;
    #else
        (void) _context;
        (void) storage_buffer;
        (void) offset;
        (void) size;
        (void) data;
    #endif
    }

    static uint32_t OpenGLGetStorageBufferSize(HContext, HStorageBuffer storage_buffer)
    {
        OpenGLStorageBuffer* buffer = (OpenGLStorageBuffer*) storage_buffer;
        return buffer ? buffer->m_Buffer.m_Base.m_Size : 0;
    }

    static void OpenGLEnableStorageBuffer(HContext _context, HStorageBuffer storage_buffer, uint32_t binding, uint32_t set)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(set < MAX_SET_COUNT && binding < MAX_BINDINGS_PER_SET_COUNT);
        context->m_CurrentStorageBuffers[set][binding] = (OpenGLStorageBuffer*) storage_buffer;
    }

#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
    static HStorageBuffer OpenGLGetBoundStorageBuffer(HContext _context, uint32_t set, uint32_t binding)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return (HStorageBuffer) context->m_CurrentStorageBuffers[set][binding];
    }

    static HVertexBuffer OpenGLGetStorageBufferVertexView(HContext, HStorageBuffer buffer)
    {
        // GL buffer objects have no fixed target. The storage buffer owns the
        // allocation even when the vertex declaration binds it as GL_ARRAY_BUFFER.
        return (HVertexBuffer) &((OpenGLStorageBuffer*) buffer)->m_Buffer;
    }
#endif

    static HVertexBuffer OpenGLNewVertexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLBuffer* vertex_buffer = new OpenGLBuffer();
        vertex_buffer->m_Base.m_Size = size;
        GLuint handle = 0;
        glGenBuffersARB(1, &handle);
        vertex_buffer->m_Id = AddNewGLHandle(context, handle);
        CHECK_GL_ERROR;
        SetVertexBufferData((HVertexBuffer) vertex_buffer, size, data, buffer_usage);
        return (HVertexBuffer) vertex_buffer;
    }

    static void OpenGLDeleteVertexBuffer(HVertexBuffer buffer)
    {
        if (!buffer)
        {
            return;
        }
        OpenGLBuffer* vertex_buffer = (OpenGLBuffer*) buffer;
        GLuint handle = GetGLHandle(g_Context, vertex_buffer->m_Id);
        glDeleteBuffersARB(1, &handle);
        CleanupGLHandle(g_Context, vertex_buffer->m_Id);
        CHECK_GL_ERROR;
        delete vertex_buffer;
    }

    static void OpenGLSetVertexBufferData(HVertexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        // NOTE: Android doesn't seem to like zero-sized vertex buffers
        if (size == 0)
        {
            return;
        }
        OpenGLBuffer* vertex_buffer = (OpenGLBuffer*) buffer;
        vertex_buffer->m_Base.m_Size = size;
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, EnsureGLBuffer(g_Context, vertex_buffer->m_Id));
        CHECK_GL_ERROR
        glBufferDataARB(GL_ARRAY_BUFFER_ARB, size, data, GetOpenGLBufferUsage(buffer_usage));
        CHECK_GL_ERROR
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR;
    }

    static void OpenGLSetVertexBufferSubData(HVertexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        DM_PROFILE(__FUNCTION__);
        if (!buffer)
        {
            return;
        }
        OpenGLBuffer* vertex_buffer = (OpenGLBuffer*) buffer;
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, GetGLHandle(g_Context, vertex_buffer->m_Id));
        CHECK_GL_ERROR;
        glBufferSubDataARB(GL_ARRAY_BUFFER_ARB, offset, size, data);
        CHECK_GL_ERROR;
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR;
    }

    static uint32_t OpenGLGetMaxElementsVertices(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_MaxElementVertices;
    }

    static void OpenGLSetIndexBufferData(HIndexBuffer buffer, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        DM_PROFILE(__FUNCTION__);
        // NOTE: WebGl doesn't seem to like zero-sized vertex buffers (very poor performance)
        if (size == 0 || !buffer)
        {
            return;
        }

        OpenGLBuffer* index_buffer = (OpenGLBuffer*) buffer;
        index_buffer->m_Base.m_Size = size;

        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, EnsureGLBuffer(g_Context, index_buffer->m_Id));
        CHECK_GL_ERROR
        glBufferDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, size, data, GetOpenGLBufferUsage(buffer_usage));
        CHECK_GL_ERROR
        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR
    }

    static HIndexBuffer OpenGLNewIndexBuffer(HContext _context, uint32_t size, const void* data, BufferUsage buffer_usage)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLBuffer* index_buffer = new OpenGLBuffer;
        GLuint handle = 0;
        glGenBuffersARB(1, &handle);
        index_buffer->m_Id = AddNewGLHandle(context, handle);
        CHECK_GL_ERROR
        OpenGLSetIndexBufferData((HIndexBuffer) index_buffer, size, data, buffer_usage);
        index_buffer->m_Base.m_Size = size;
        return (HIndexBuffer) index_buffer;
    }

    static void OpenGLDeleteIndexBuffer(HIndexBuffer buffer)
    {
        if (!buffer)
        {
            return;
        }

        OpenGLBuffer* index_buffer = (OpenGLBuffer*) buffer;
        GLuint handle = GetGLHandle(g_Context, index_buffer->m_Id);
        glDeleteBuffersARB(1, &handle);
        CleanupGLHandle(g_Context, index_buffer->m_Id);
        CHECK_GL_ERROR;
        delete index_buffer;
    }

    static void OpenGLSetIndexBufferSubData(HIndexBuffer buffer, uint32_t offset, uint32_t size, const void* data)
    {
        if (!buffer)
        {
            return;
        }
        DM_PROFILE(__FUNCTION__);
        OpenGLBuffer* index_buffer = (OpenGLBuffer*) buffer;
        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, GetGLHandle(g_Context, index_buffer->m_Id));
        CHECK_GL_ERROR;
        glBufferSubDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, offset, size, data);
        CHECK_GL_ERROR;
        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR;
    }

    static bool OpenGLIsIndexBufferFormatSupported(HContext _context, IndexBufferFormat format)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return (context->m_IndexBufferFormatSupport & (1 << format)) != 0;
    }

    // NOTE: This function doesn't seem to be used anywhere?
    static uint32_t OpenGLGetMaxElementsIndices(HContext _context)
    {
        return 0;
    }

    static HVertexDeclaration OpenGLNewVertexDeclaration(HContext _context, HVertexStreamDeclaration stream_declaration)
    {
        VertexDeclaration* vd = new VertexDeclaration;
        memset(vd, 0, sizeof(VertexDeclaration));

        uint32_t stream_count = stream_declaration->m_Streams.Size();
        vd->m_Streams = new VertexDeclaration::Stream[stream_count];
        vd->m_Stride = 0;
        for (uint32_t i = 0; i < stream_count; i++)
        {
            vd->m_Streams[i].m_NameHash  = stream_declaration->m_Streams[i].m_NameHash;
            vd->m_Streams[i].m_Location  = -1;
            vd->m_Streams[i].m_Size      = stream_declaration->m_Streams[i].m_Size;
            vd->m_Streams[i].m_Type      = stream_declaration->m_Streams[i].m_Type;
            vd->m_Streams[i].m_Normalize = stream_declaration->m_Streams[i].m_Normalize;
            vd->m_Streams[i].m_Offset    = vd->m_Stride;
            vd->m_Streams[i].m_Reserved0 = 0;
            memset(vd->m_Streams[i].m_Reserved1, 0, sizeof(vd->m_Streams[i].m_Reserved1));

            vd->m_Stride += stream_declaration->m_Streams[i].m_Size * GetTypeSize(stream_declaration->m_Streams[i].m_Type);
        }
        vd->m_StreamCount = stream_count;
        vd->m_StepFunction = stream_declaration->m_StepFunction;
        return vd;
    }

    static HVertexDeclaration OpenGLNewVertexDeclarationStride(HContext _context, HVertexStreamDeclaration stream_declaration, uint32_t stride)
    {
        HVertexDeclaration vd = OpenGLNewVertexDeclaration(_context, stream_declaration);
        vd->m_Stride = stride;
        return vd;
    }

    static void BindVertexDeclarationProgram(HContext _context, HVertexDeclaration vertex_declaration, HProgram program)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLProgram* program_ptr = (OpenGLProgram*) program;
        uint32_t n = vertex_declaration->m_StreamCount;
        VertexDeclaration::Stream* streams = &vertex_declaration->m_Streams[0];
        for (uint32_t i = 0; i < n; i++)
        {
            int32_t location = -1;
            for (int j = 0; j < program_ptr->m_Attributes.Size(); ++j)
            {
                if (program_ptr->m_Attributes[j].m_NameHash == streams[i].m_NameHash)
                {
                    location = program_ptr->m_Attributes[j].m_Location;
                    break;
                }
            }

            if (location != -1)
            {
                streams[i].m_Location = location;
            }
            else
            {
                CLEAR_GL_ERROR
                // TODO: Disabled irritating warning? Should we care about not used streams?
                //dmLogWarning("Vertex attribute %s is not active or defined", streams[i].m_Name);
                streams[i].m_Location = -1;
            }
        }

        vertex_declaration->m_BoundForProgram     = program;
        vertex_declaration->m_ModificationVersion = context->m_ModificationVersion;
    }

    static void OpenGLEnableVertexBuffer(HContext _context, HVertexBuffer buffer, uint32_t binding_index)
    {
        OpenGLBuffer* vertex_buffer = (OpenGLBuffer*) buffer;
        OpenGLContext* context = (OpenGLContext*) _context;
        glBindBufferARB(GL_ARRAY_BUFFER, GetGLHandle(context, vertex_buffer->m_Id));
        CHECK_GL_ERROR;
    }

    static void OpenGLDisableVertexBuffer(HContext _context, HVertexBuffer vertex_buffer)
    {
        // NOP
    }

    static inline uint32_t GetSubVectorBindCount(uint32_t size)
    {
        // Not sure if this supports mat2?
        if (size == 9)       return 3;
        else if (size == 16) return 4;
        return 1;
    }

    static inline void SetVertexAttribute(OpenGLContext* context, int32_t loc, uint32_t component_count, GLenum opengl_type, bool normalize, uint32_t stride, uint32_t offset, VertexStepFunction step_function)
    {
    #if 0
        dmLogInfo("Attribute: %d, %d, %d, %d, %d, %d", loc, component_count, opengl_type, normalize, stride, offset);
    #endif

        // TODO: We should cache these bindings and skip applying them if they haven't changed
        glEnableVertexAttribArray(loc);
        CHECK_GL_ERROR;

        glVertexAttribPointer(
            loc,
            component_count,
            opengl_type,
            normalize,
            stride,
            (GLvoid*) (size_t) offset); // The starting point of the VBO, for the vertices
        CHECK_GL_ERROR;

        if (context->m_InstancingSupport)
        {
            glVertexAttribDivisor(loc, step_function);
            CHECK_GL_ERROR;
        }
    }

    static void OpenGLEnableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration, uint32_t binding_index, uint32_t base_offset, HProgram program)
    {
        assert(_context);
        assert(vertex_declaration);

        OpenGLContext* context = (OpenGLContext*) _context;

        if (glBindVertexArray)
            glBindVertexArray(GetGLHandle(context, context->m_GlobalVAO));

        if (context->m_ModificationVersion != vertex_declaration->m_ModificationVersion || vertex_declaration->m_BoundForProgram != program)
        {
            BindVertexDeclarationProgram(_context, vertex_declaration, program);
        }

        for (uint32_t i = 0; i < vertex_declaration->m_StreamCount; i++)
        {
            if (vertex_declaration->m_Streams[i].m_Location != -1)
            {
                uint32_t sub_vector_bind_count = GetSubVectorBindCount(vertex_declaration->m_Streams[i].m_Size);
                uint32_t base_location = vertex_declaration->m_Streams[i].m_Location;
                uint32_t stream_offset = base_offset + vertex_declaration->m_Streams[i].m_Offset;
                uint32_t sub_vector_component_count = sub_vector_bind_count > 1 ? sub_vector_bind_count : vertex_declaration->m_Streams[i].m_Size;

                for (uint32_t j = 0; j < sub_vector_bind_count; ++j)
                {
                    SetVertexAttribute(
                        context,
                        base_location + j,
                        sub_vector_component_count,
                        GetOpenGLType(vertex_declaration->m_Streams[i].m_Type),
                                      vertex_declaration->m_Streams[i].m_Normalize,
                                      vertex_declaration->m_Stride,
                                      stream_offset + j * GetTypeSize(vertex_declaration->m_Streams[i].m_Type) * sub_vector_component_count,
                                      vertex_declaration->m_StepFunction);
                }
            }
        }
    }

    static void OpenGLDisableVertexDeclaration(HContext _context, HVertexDeclaration vertex_declaration)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        assert(vertex_declaration);

        for (uint32_t i = 0; i < vertex_declaration->m_StreamCount; i++)
        {
            if (vertex_declaration->m_Streams[i].m_Location != -1)
            {
                uint32_t sub_vector_count = GetSubVectorBindCount(vertex_declaration->m_Streams[i].m_Size);
                int32_t base_location = vertex_declaration->m_Streams[i].m_Location;

                for (int j = 0; j < sub_vector_count; ++j)
                {
                    glDisableVertexAttribArray(base_location + j);
                    CHECK_GL_ERROR;
                }
            }
        }

        glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR;

        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
        CHECK_GL_ERROR;
    }

    static inline GLint GetDepthBufferFormat(OpenGLContext* context)
    {
         return context->m_DepthBufferBits == 16 ?
            DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH16 :
            DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24;
    }

    static inline void GetOpenGLSetTextureParams(OpenGLContext* context, TextureFormat format, GLint& gl_internal_format, GLenum& gl_format, GLenum& gl_type)
    {
        #define ES2_ENUM_WORKAROUND(var, value) if (!context->m_IsGles3Version) var = value

    #ifdef __EMSCRIPTEN__
        #define EMSCRIPTEN_ES2_BACKWARDS_COMPAT(var, value) ES2_ENUM_WORKAROUND(var, value)
    #else
        #define EMSCRIPTEN_ES2_BACKWARDS_COMPAT(var, value)
    #endif
    #ifdef __ANDROID__
        #define ANDROID_ES2_BACKWARDS_COMPAT(var, value) ES2_ENUM_WORKAROUND(var, value)
    #else
        #define ANDROID_ES2_BACKWARDS_COMPAT(var, value)
    #endif

        switch (format)
        {
        case TEXTURE_FORMAT_LUMINANCE:
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE;
            break;
        case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE_ALPHA;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_LUMINANCE_ALPHA;
            break;
        case TEXTURE_FORMAT_RGB:
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            break;
        case TEXTURE_FORMAT_RGBA:
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            break;
        case TEXTURE_FORMAT_RGB_16BPP:
            gl_type            = DMGRAPHICS_TYPE_UNSIGNED_SHORT_565;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            break;
        case TEXTURE_FORMAT_RGBA_16BPP:
            gl_type            = DMGRAPHICS_TYPE_UNSIGNED_SHORT_4444;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            break;

        case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:   gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_2BPPV1; break;
        case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:   gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGB_PVRTC_4BPPV1; break;
        case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:  gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1; break;
        case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:  gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1; break;
        case TEXTURE_FORMAT_RGB_ETC1:
            // ETC1 data decodes identically under ETC2. Prefer the ETC2 enum when available:
            // Safari/WebGL2 rejects ETC1_RGB8_OES, and it is never legal for array textures.
            gl_format = context->m_RGB8ETC2Support ? DMGRAPHICS_TEXTURE_FORMAT_RGB8_ETC2
                                                   : DMGRAPHICS_TEXTURE_FORMAT_RGB_ETC1;
            break;
        case TEXTURE_FORMAT_R_ETC2:             gl_format = DMGRAPHICS_TEXTURE_FORMAT_R11_EAC; break;
        case TEXTURE_FORMAT_RG_ETC2:            gl_format = DMGRAPHICS_TEXTURE_FORMAT_RG11_EAC; break;
        case TEXTURE_FORMAT_RGBA_ETC2:          gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA8_ETC2_EAC; break;

        case TEXTURE_FORMAT_RGBA_ASTC_4X4:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_4x4_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_5X4:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x4_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_5X5:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_5x5_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_6X5:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x5_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_6X6:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_6x6_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_8X5:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x5_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_8X6:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x6_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_8X8:      gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_8x8_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_10X5:     gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x5_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_10X6:     gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x6_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_10X8:     gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x8_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_10X10:    gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_10x10_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_12X10:    gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x10_KHR; break;
        case TEXTURE_FORMAT_RGBA_ASTC_12X12:    gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_ASTC_12x12_KHR; break;

        case TEXTURE_FORMAT_RGB_BC1:            gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGB_DXT1; break;
        case TEXTURE_FORMAT_RGBA_BC3:           gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_DXT5; break;
        case TEXTURE_FORMAT_R_BC4:              gl_format = DMGRAPHICS_TEXTURE_FORMAT_RED_RGTC1; break;
        case TEXTURE_FORMAT_RG_BC5:             gl_format = DMGRAPHICS_TEXTURE_FORMAT_RG_RGTC2; break;
        case TEXTURE_FORMAT_RGBA_BC7:           gl_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA_BPTC_UNORM; break;

        // Float formats
        case TEXTURE_FORMAT_RGB16F:
            gl_type            = DMGRAPHICS_TYPE_HALF_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGB16F;
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_internal_format, DMGRAPHICS_TEXTURE_FORMAT_RGB);
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            ANDROID_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            break;
        case TEXTURE_FORMAT_RGB32F:
            gl_type            = GL_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGB;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGB32F;
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_internal_format, DMGRAPHICS_TEXTURE_FORMAT_RGB);
            break;
        case TEXTURE_FORMAT_RGBA16F:
            gl_type            = DMGRAPHICS_TYPE_HALF_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA16F;
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_internal_format, DMGRAPHICS_TEXTURE_FORMAT_RGBA);
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            ANDROID_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            break;
        case TEXTURE_FORMAT_RGBA32F:
            gl_type            = GL_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RGBA;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RGBA32F;
            EMSCRIPTEN_ES2_BACKWARDS_COMPAT(gl_internal_format, DMGRAPHICS_TEXTURE_FORMAT_RGBA);
            break;
        case TEXTURE_FORMAT_R16F:
            gl_type            = DMGRAPHICS_TYPE_HALF_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RED;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_R16F;
            ANDROID_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            break;
        case TEXTURE_FORMAT_R32F:
            gl_type            = GL_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RED;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_R32F;
            break;
        case TEXTURE_FORMAT_RG16F:
            gl_type            = DMGRAPHICS_TYPE_HALF_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RG;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RG16F;
            ANDROID_ES2_BACKWARDS_COMPAT(gl_type, DMGRAPHICS_TYPE_HALF_FLOAT_OES);
            break;
        case TEXTURE_FORMAT_RG32F:
            gl_type            = GL_FLOAT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RG;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_RG32F;
            break;
        case TEXTURE_FORMAT_R32UI:
            gl_type            = GL_UNSIGNED_INT;
            gl_format          = DMGRAPHICS_TEXTURE_FORMAT_RED_INTEGER;
            gl_internal_format = DMGRAPHICS_TEXTURE_FORMAT_R32UI;
            break;
        case TEXTURE_FORMAT_DEPTH:
            // GLES requires an integer upload type for normalized depth storage.
            gl_type            = GL_UNSIGNED_INT;
            gl_format          = GL_DEPTH_COMPONENT;
            gl_internal_format = GetDepthBufferFormat(context);
        #ifdef __EMSCRIPTEN__
            gl_internal_format = context->m_IsGles3Version ? GL_DEPTH_COMPONENT24 : DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH16;
        #endif
            break;

        default:
            assert(0);
            dmLogError("Texture format %s is not a valid format.", GetTextureFormatLiteral(format));
            break;
        }

    #undef ES2_ENUM_WORKAROUND
    #undef EMSCRIPTEN_ES2_BACKWARDS_COMPAT
    #undef ANDROID_ES2_BACKWARDS_COMPAT
    }

    static bool BindComputeImage(OpenGLContext* context, OpenGLTexture* tex, uint32_t unit, uint32_t id_index, Type type, bool do_unbind = false)
    {
    #ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
        if (!context->m_ComputeSupport)
            return false;

        // Bind image uniforms as images; all other texture resources use combined samplers.
        if (type == TYPE_IMAGE_2D || type == TYPE_IMAGE_3D)
        {
            GLenum access            = DMGRAPHICS_READ_ONLY;
            GLenum gl_format         = 0;
            GLenum gl_type           = GL_UNSIGNED_BYTE;
            GLint gl_internal_format = 0;
            GLuint id                = 0;
            GetOpenGLSetTextureParams(context, tex->m_Base.m_Format, gl_internal_format, gl_format, gl_type);

            // We need a valid texture regardless of bind/unbind
            if (!do_unbind)
            {
                id     = GetGLHandle(context, tex->m_TextureIds[id_index]);
                access = tex->m_Base.m_UsageHintFlags & TEXTURE_USAGE_FLAG_STORAGE ? DMGRAPHICS_READ_WRITE : DMGRAPHICS_READ_ONLY;
            }
            glBindImageTexture(unit, id, 0, GL_FALSE, 0, access, gl_internal_format);
            CHECK_GL_ERROR;

            return true;
        }
    #endif
        return false;
    }

    static GLenum GetOpenGLTextureFilter(TextureFilter texture_filter)
    {
        switch(texture_filter)
        {
            case TEXTURE_FILTER_DEFAULT:
                return 0;
            case TEXTURE_FILTER_NEAREST:
                return GL_NEAREST;
            case TEXTURE_FILTER_LINEAR:
                return GL_LINEAR;
            case TEXTURE_FILTER_NEAREST_MIPMAP_NEAREST:
                return GL_NEAREST_MIPMAP_NEAREST;
            case TEXTURE_FILTER_NEAREST_MIPMAP_LINEAR:
                return GL_NEAREST_MIPMAP_LINEAR;
            case TEXTURE_FILTER_LINEAR_MIPMAP_NEAREST:
                return GL_LINEAR_MIPMAP_NEAREST;
            case TEXTURE_FILTER_LINEAR_MIPMAP_LINEAR:
                return GL_LINEAR_MIPMAP_LINEAR;
            default:
                assert("Unsupported texture filter!");
                return 0;
        }
    }

    static inline GLenum GetNonMipMapVersionOfFilter(GLenum filter)
    {
        switch (filter)
        {
            case GL_NEAREST:
            case GL_NEAREST_MIPMAP_NEAREST:
            case GL_NEAREST_MIPMAP_LINEAR:
                return GL_NEAREST;
            default:
                return GL_LINEAR;
        }
    }

    static inline GLenum GetOpenGLTextureWrap(TextureWrap wrap)
    {
        switch (wrap)
        {
            case TEXTURE_WRAP_CLAMP_TO_BORDER:
            #ifndef GL_ARB_multitexture
                return 0x812D;
            #else
                return GL_CLAMP_TO_BORDER;
            #endif
            case TEXTURE_WRAP_CLAMP_TO_EDGE:
            #ifndef GL_ARB_multitexture
                return 0x812F;
            #else
                return GL_CLAMP_TO_EDGE;
            #endif
            case TEXTURE_WRAP_MIRRORED_REPEAT:
            #ifndef GL_ARB_multitexture
                return 0x8370;
            #else
                return GL_MIRRORED_REPEAT;
            #endif
            case TEXTURE_WRAP_REPEAT:
                return GL_REPEAT;
            default:
                assert(0 && "Unsupported texture wrap");
                return GL_REPEAT;
        }
    }

    // Rendering can be resumed after a restore without reloading the resources, and a reload can skip or fail
    // on a program, which then has nothing to draw with
    static inline bool IsUnlinkedProgramEnabled(OpenGLContext* context)
    {
        return context->m_CurrentProgram && context->m_CurrentProgram->m_LinkedGeneration != context->m_GLHandlesGeneration;
    }

    // Returns false when there is nothing to draw with
    static bool DrawSetup(OpenGLContext* context)
    {
        if (IsUnlinkedProgramEnabled(context))
        {
            return false;
        }

        ApplyPipelineState(context);

        OpenGLProgram* program = context->m_CurrentProgram;

        // Uniform buffers only supported on ES3
        if (context->m_IsGles3Version)
        {
            for (int i = 0; i < program->m_UniformBuffers.Size(); ++i)
            {
                OpenGLScratchUniformBuffer& ubo = program->m_UniformBuffers[i];
                OpenGLUniformBuffer* bound_ubo = context->m_CurrentUniformBuffers[ubo.m_ResourceSet][ubo.m_ResourceBinding];

                if (bound_ubo)
                {
                    ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[ubo.m_ResourceSet][ubo.m_ResourceBinding];
                    UniformBufferLayout* pgm_layout = (UniformBufferLayout*) pgm_res.m_BindingUserData;

                    if (!IsUniformBufferLayoutCompatible(bound_ubo->m_BaseUniformBuffer.m_Layout, bound_ubo->m_BaseUniformBuffer.m_Size, *pgm_layout, pgm_res.m_Res->m_BindingInfo.m_BlockSize))
                    {
                        dmLogWarning("Uniform buffer with hash %d has an incompatible layout with the currently bound program at the shader binding '%s' (hash=%d)",
                            bound_ubo->m_BaseUniformBuffer.m_Layout,
                            pgm_res.m_Res->m_Name,
                            *pgm_layout);

                        // Fallback to the scratch buffer uniform setup
                        OpenGLDisableUniformBuffer((HContext) context, (HUniformBuffer) bound_ubo);
                        bound_ubo = 0;
                    }
                }

                if (bound_ubo)
                {
                    glBindBufferBase(GL_UNIFORM_BUFFER, ubo.m_BindPoint, EnsureGLUniformBuffer(context, bound_ubo));
                    CHECK_GL_ERROR;
                }
                else
                {
                    if (ubo.m_ActiveUniforms > 0)
                    {
                        glBindBufferBase(GL_UNIFORM_BUFFER, ubo.m_BindPoint, GetGLHandle(context, ubo.m_Id));
                        CHECK_GL_ERROR;

                        if (ubo.m_Dirty > 0)
                        {
                            glBindBuffer(GL_UNIFORM_BUFFER, GetGLHandle(context, ubo.m_Id));
                            CHECK_GL_ERROR;
                            glBufferData(GL_UNIFORM_BUFFER, ubo.m_BlockSize, ubo.m_BlockMemory, GL_STATIC_DRAW);
                            CHECK_GL_ERROR;
                            ubo.m_Dirty = false;
                        }
                    }
                }
            }
        }

    #if defined(GL_SHADER_STORAGE_BUFFER)
        if (context->m_StorageBufferSupport)
        {
            for (uint32_t i = 0; i < program->m_BaseProgram.m_ShaderMeta.m_StorageBuffers.Size(); ++i)
            {
                const ShaderResourceBinding& resource = program->m_BaseProgram.m_ShaderMeta.m_StorageBuffers[i];
                OpenGLStorageBuffer* buffer = context->m_CurrentStorageBuffers[resource.m_Set][resource.m_Binding];
                glBindBufferBase(GL_SHADER_STORAGE_BUFFER, program->m_StorageBufferBindings[i], buffer ? EnsureGLStorageBuffer(context, buffer) : 0);
                CHECK_GL_ERROR;
            }
        }
    #endif

    #if !defined(GL_ES_VERSION_3_0) && defined(GL_ES_VERSION_2_0) && !defined(__EMSCRIPTEN__)  && !defined(ANDROID)
        glEnable(GL_TEXTURE_2D);
        CHECK_GL_ERROR;
    #endif

        for (int unit = 0; unit < DM_MAX_TEXTURE_UNITS; ++unit)
        {
            if (context->m_CurrentTextures[unit].m_Texture)
            {
                OpenGLTextureBinding& binding = context->m_CurrentTextures[unit];

                DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
                OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, binding.m_Texture);
                if (!tex)
                {
                    continue;
                }

                glActiveTexture(TEXTURE_UNIT_NAMES[unit]);
                CHECK_GL_ERROR;

                uint8_t id_index = binding.m_TextureIdIndex;

                bool bind_as_texture = true;
                if (tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_2D || tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D)
                {
                    bind_as_texture = !BindComputeImage(context, tex, unit, id_index, context->m_CurrentProgram->m_TextureUnitTypes[unit], false);
                }

                if (bind_as_texture)
                {
                    GLenum gl_type   = GetOpenGLTextureType(tex->m_Base.m_Type);
                    GLuint gl_handle = GetGLHandle(context, tex->m_TextureIds[id_index]);
                    glBindTexture(gl_type, gl_handle);
                    CHECK_GL_ERROR;

                    // A texture lost with the context has no GL object to set parameters on. Its next upload
                    // creates one with the sampler state kept here.
                    if (gl_handle == 0)
                    {
                        tex->m_Sampler = tex->m_SamplerDirty;
                        continue;
                    }

                    if (tex->m_Sampler.m_MinFilter != tex->m_SamplerDirty.m_MinFilter)
                    {
                        TextureFilter minfilter = tex->m_SamplerDirty.m_MinFilter;
                        if (minfilter == TEXTURE_FILTER_DEFAULT)
                        {
                            minfilter = context->m_BaseContext.m_DefaultTextureMinFilter;
                        }

                        GLenum gl_min_filter = GetOpenGLTextureFilter(minfilter);

                        // Using a mipmapped min filter without any mipmaps will break the sampler
                        if (tex->m_Base.m_MipMapCount <= 1)
                        {
                            gl_min_filter = GetNonMipMapVersionOfFilter(gl_min_filter);
                        }

                        glTexParameteri(gl_type, GL_TEXTURE_MIN_FILTER, gl_min_filter);
                        CHECK_GL_ERROR;
                    }

                    if (tex->m_Sampler.m_MagFilter != tex->m_SamplerDirty.m_MagFilter)
                    {
                        TextureFilter magfilter = tex->m_SamplerDirty.m_MagFilter;
                        if (magfilter == TEXTURE_FILTER_DEFAULT)
                        {
                            magfilter = context->m_BaseContext.m_DefaultTextureMagFilter;
                        }

                        GLenum gl_mag_filter = GetOpenGLTextureFilter(magfilter);
                        glTexParameteri(gl_type, GL_TEXTURE_MAG_FILTER, gl_mag_filter);
                        CHECK_GL_ERROR;
                    }

                    if (tex->m_Sampler.m_AddressModeU != tex->m_SamplerDirty.m_AddressModeU)
                    {
                        glTexParameteri(gl_type, GL_TEXTURE_WRAP_S, GetOpenGLTextureWrap(tex->m_SamplerDirty.m_AddressModeU));
                        CHECK_GL_ERROR;
                    }

                    if (tex->m_Sampler.m_AddressModeV != tex->m_SamplerDirty.m_AddressModeV)
                    {
                        glTexParameteri(gl_type, GL_TEXTURE_WRAP_T, GetOpenGLTextureWrap(tex->m_SamplerDirty.m_AddressModeV));
                        CHECK_GL_ERROR;
                    }

                    if ((IsTextureType3D(tex->m_Base.m_Type) || tex->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_3D) &&
                        tex->m_Sampler.m_AddressModeW != tex->m_SamplerDirty.m_AddressModeW)
                    {
                        glTexParameteri(gl_type, DMGRAPHICS_TEXTURE_WRAP_R, GetOpenGLTextureWrap(tex->m_SamplerDirty.m_AddressModeW));
                        CHECK_GL_ERROR;
                    }

                    if (context->m_AnisotropySupport && tex->m_Sampler.m_MaxAnisotropy != tex->m_SamplerDirty.m_MaxAnisotropy && tex->m_SamplerDirty.m_MaxAnisotropy > 1.0)
                    {
                        glTexParameterf(gl_type, GL_TEXTURE_MAX_ANISOTROPY_EXT, tex->m_SamplerDirty.m_MaxAnisotropy);
                        CHECK_GL_ERROR;
                    }

                    tex->m_Sampler = tex->m_SamplerDirty;
                }
            }
        }
        return true;
    }

    static void OpenGLStorageBufferBarrier(OpenGLContext* context, bool indirect)
    {
    #if defined(GL_SHADER_STORAGE_BUFFER) && defined(DM_HAVE_OPENGL_COMPUTE_SUPPORT)
        // Indirect draws also read storage buffers as arguments and vertex data,
        // even when the draw shader itself declares no storage buffers.
        if (indirect || (context->m_StorageBufferSupport && !context->m_CurrentProgram->m_BaseProgram.m_ShaderMeta.m_StorageBuffers.Empty()))
        {
            // Order readonly draws before later shader writes too. A barrier
            // after the writer cannot protect reads from an earlier draw.
            glMemoryBarrier(DMGRAPHICS_BARRIER_BIT_SHADER_STORAGE);
            if (context->m_CurrentProgram->m_BaseProgram.m_WritesStorageBuffers)
                context->m_StorageBufferUpdateBarrierPending = 1;
            CHECK_GL_ERROR;
        }
    #else
        (void) context;
        (void) indirect;
    #endif
    }

    static void OpenGLDrawElements(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, Type type, HIndexBuffer buffer, uint32_t instance_count)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        assert(buffer);

        OpenGLBuffer* index_buffer = (OpenGLBuffer*) buffer;
        OpenGLContext* context = (OpenGLContext*) _context;

        if (!DrawSetup(context))
        {
            return;
        }

        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER, GetGLHandle(context, index_buffer->m_Id));
        CHECK_GL_ERROR;

        if (context->m_InstancingSupport)
        {
            glDrawElementsInstanced(GetOpenGLPrimitiveType(prim_type), count, GetOpenGLType(type), (GLvoid*)(uintptr_t) first, dmMath::Max((uint32_t) 1, instance_count));
            CHECK_GL_ERROR;
        }
        else
        {
            glDrawElements(GetOpenGLPrimitiveType(prim_type), count, GetOpenGLType(type), (GLvoid*)(uintptr_t) first);
            CHECK_GL_ERROR
        }
        OpenGLStorageBufferBarrier(context, false);
    }

#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
    static void OpenGLDrawElementsIndirect(HContext _context, PrimitiveType prim_type, Type type, HIndexBuffer indices, HStorageBuffer arguments, uint32_t offset)
    {
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLBuffer* index_buffer = (OpenGLBuffer*) indices;
        OpenGLStorageBuffer* argument_buffer = (OpenGLStorageBuffer*) arguments;
        if (!DrawSetup(context))
        {
            return;
        }

        glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER, GetGLHandle(context, index_buffer->m_Id));
        glBindBufferARB(GL_DRAW_INDIRECT_BUFFER, EnsureGLStorageBuffer(context, argument_buffer));
        // Compaction writes both the draw arguments and the instance attributes.
        glMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT);
        glDrawElementsIndirect(GetOpenGLPrimitiveType(prim_type), GetOpenGLType(type), (const void*)(uintptr_t) offset);
        glBindBufferARB(GL_DRAW_INDIRECT_BUFFER, 0);
        CHECK_GL_ERROR;
        OpenGLStorageBufferBarrier(context, true);
    }
#endif

    static void OpenGLDraw(HContext _context, PrimitiveType prim_type, uint32_t first, uint32_t count, uint32_t instance_count)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        DM_PROFILE(__FUNCTION__);
        DM_PROPERTY_ADD_U32(rmtp_DrawCalls, 1);
        assert(context);

        if (!DrawSetup(context))
        {
            return;
        }

        if (context->m_InstancingSupport)
        {
            glDrawArraysInstanced(GetOpenGLPrimitiveType(prim_type), first, count, dmMath::Max((uint32_t) 1, instance_count));
            CHECK_GL_ERROR;
        }
        else
        {
            glDrawArrays(GetOpenGLPrimitiveType(prim_type), first, count);
            CHECK_GL_ERROR
        }
        OpenGLStorageBufferBarrier(context, false);
    }

    static void OpenGLDispatchCompute(HContext _context, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z)
    {
    #ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
        OpenGLContext* context = (OpenGLContext*) _context;
        if (context->m_ComputeSupport)
        {
            DM_PROFILE(__FUNCTION__);
            DM_PROPERTY_ADD_U32(rmtp_DispatchCalls, 1);

            if (!DrawSetup(context))
            {
                return;
            }

            glDispatchCompute(group_count_x, group_count_y, group_count_z);
            CHECK_GL_ERROR;

            glMemoryBarrier(DMGRAPHICS_BARRIER_BIT_SHADER_IMAGE_ACCESS |
                            DMGRAPHICS_BARRIER_BIT_TEXTURE_FETCH |
                            DMGRAPHICS_BARRIER_BIT_SHADER_STORAGE);
            if (context->m_CurrentProgram->m_BaseProgram.m_WritesStorageBuffers)
                context->m_StorageBufferUpdateBarrierPending = 1;
            CHECK_GL_ERROR;
        }
    #endif
    }

    static const char* GetShaderStageName(GLenum type)
    {
        switch(type)
        {
            case GL_VERTEX_SHADER:                  return "vertex";
            case GL_FRAGMENT_SHADER:                return "fragment";
            case DMGRAPHICS_TYPE_COMPUTE_SHADER:    return "compute";
            default:                                return "unknown";
        }
    }

    #define SHADERDESC_ENUM_TO_STR_CASE(x) case ShaderDesc::x: return #x;

    static const char* GetShaderProgramLanguageLiteral(ShaderDesc::Language language)
    {
        switch(language)
        {
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_GLSL_SM120);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_GLES_SM100);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_GLES_SM300);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_GLSL_SM430);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_GLSL_SM330);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_SPIRV);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_PSSL);
            SHADERDESC_ENUM_TO_STR_CASE(LANGUAGE_WGSL);
            default:break;
        }
        return "<unknown ShaderDesc::Language>";
    }

    #undef SHADERDESC_ENUM_TO_STR_CASE

    static const char* GetShaderVariantName(const ShaderDesc::Shader* shader)
    {
        return shader->m_VariantTextureArray ? "texture-array fallback" : "base";
    }

    static void SetShaderCreateError(GLenum type, const ShaderDesc::Shader* shader, const char* source_path, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!error_buffer || error_buffer_size == 0)
            return;

        const char* stage = GetShaderStageName(type);
        const char* language = GetShaderProgramLanguageLiteral(shader->m_Language);
        const char* variant = GetShaderVariantName(shader);
        if (source_path && source_path[0])
            dmSnPrintf(error_buffer, error_buffer_size, "Unable to create %s shader '%s'.\nVariant: %s (%s).", stage, source_path, language, variant);
        else
            dmSnPrintf(error_buffer, error_buffer_size, "Unable to create %s shader.\nVariant: %s (%s).", stage, language, variant);
    }

    static void SetShaderCompileError(GLenum type, const ShaderDesc::Shader* shader, const char* source_path, const char* driver_log, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!error_buffer || error_buffer_size == 0)
            return;

        const char* stage = GetShaderStageName(type);
        const char* log = driver_log && driver_log[0] ? driver_log : "No compiler log was provided by the graphics driver.";
        const char* language = GetShaderProgramLanguageLiteral(shader->m_Language);
        const char* variant = GetShaderVariantName(shader);
        if (source_path && source_path[0])
            dmSnPrintf(error_buffer, error_buffer_size, "Unable to compile %s shader '%s'.\nVariant: %s (%s).\nError: %s", stage, source_path, language, variant, log);
        else
            dmSnPrintf(error_buffer, error_buffer_size, "Unable to compile %s shader.\nVariant: %s (%s).\nError: %s", stage, language, variant, log);
    }

    static GLuint DoCreateShader(HContext _context, GLenum type, ShaderDesc::Shader* ddf_shader, const char* source_path, char* error_buffer, uint32_t error_buffer_size)
    {
        GLuint shader_id = glCreateShader(type);
        CHECK_GL_ERROR;
        if (shader_id == 0)
        {
            SetShaderCreateError(type, ddf_shader, source_path, error_buffer, error_buffer_size);
            return 0;
        }

        GLint size = ddf_shader->m_Source.m_Count;
        glShaderSource(shader_id, 1, (const GLchar**) &ddf_shader->m_Source.m_Data, &size);
        CHECK_GL_ERROR;
        glCompileShader(shader_id);
        CHECK_GL_ERROR;

        GLint status;
        glGetShaderiv(shader_id, GL_COMPILE_STATUS, &status);
        if (status == 0)
        {
            GLint log_length = 0;
            glGetShaderiv(shader_id, GL_INFO_LOG_LENGTH, &log_length);

            char* log = 0;
            if (log_length > 0)
            {
                log = (char*) malloc(log_length + 1);
                GLsizei written = 0;
                glGetShaderInfoLog(shader_id, log_length, &written, log);
                log[written] = 0;
            }
            SetShaderCompileError(type, ddf_shader, source_path, log, error_buffer, error_buffer_size);
            free(log);
            glDeleteShader(shader_id);
            return 0;
        }

        return shader_id;
    }

    static OpenGLShader* CreateShader(HContext _context, GLenum type, ShaderDesc::Shader* ddf_shader, const char* source_path, char* error_buffer, uint32_t error_buffer_size)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        GLuint shader_id = DoCreateShader(_context, type, ddf_shader, source_path, error_buffer, error_buffer_size);
        if (!shader_id)
        {
            return 0;
        }
        OpenGLShader* shader = new OpenGLShader();
        shader->m_Id         = AddNewGLHandle(context, shader_id);
        shader->m_Language   = ddf_shader->m_Language;

        switch(type)
        {
            case GL_VERTEX_SHADER:
                shader->m_Stage = SHADER_STAGE_FLAG_VERTEX;
                break;
            case GL_FRAGMENT_SHADER:
                shader->m_Stage = SHADER_STAGE_FLAG_FRAGMENT;
                break;
            case DMGRAPHICS_TYPE_COMPUTE_SHADER:
                shader->m_Stage = SHADER_STAGE_FLAG_COMPUTE;
                break;
            default:
                break;
        }

        return shader;
    }

    static void BuildAttributes(OpenGLProgram* program_ptr)
    {
        GLint num_attributes;
        GLuint program_handle = GetGLHandle(g_Context, program_ptr->m_Id);
        glGetProgramiv(program_handle, GL_ACTIVE_ATTRIBUTES, &num_attributes);
        CHECK_GL_ERROR;

        program_ptr->m_Attributes.SetCapacity(num_attributes);
        program_ptr->m_Attributes.SetSize(num_attributes);

        char attribute_name[256];
        for (int i = 0; i < num_attributes; ++i)
        {
            OpenGLVertexAttribute& attr = program_ptr->m_Attributes[i];
            // WebGL writes nothing here if the context gets lost meanwhile
            GLsizei attr_len  = 0;
            GLint   attr_size = 0;
            GLenum  attr_type = 0;
            attribute_name[0] = 0;
            glGetActiveAttrib(program_handle, i,
                sizeof(attribute_name),
                &attr_len,
                &attr_size,
                &attr_type,
                attribute_name);
            CHECK_GL_ERROR;

            attr.m_Location = glGetAttribLocation(program_handle, attribute_name);
            attr.m_NameHash = dmHashString64(attribute_name);
            attr.m_Count    = attr_size;
            attr.m_Type     = attr_type;
            CHECK_GL_ERROR;
        }
    }

    static inline char* GetBaseUniformName(char* str, uint32_t len, bool strip_namespace)
    {
        char* ptr = str;
        char* write = ptr;
        for (uint32_t i = 0; i < len && ptr[i]; ++i)
        {
            if (ptr[i] == '[')
            {
                while (i < len && ptr[i] && ptr[i] != ']')
                {
                    ++i;
                }
            }
            else
            {
                *write++ = ptr[i];
            }
        }
        *write = 0;

        if (!strip_namespace)
        {
            return ptr;
        }

        uint32_t normalized_len = strlen(ptr);
        for (int i = (int) normalized_len - 1; i >= 0; i--)
        {
            if (ptr[i] == '.')
            {
                return &ptr[i+1];
            }
        }

        return str;
    }

    static inline int FindNamespace(char* str, uint32_t len)
    {
        // Look for the first dot in the string
        for (int i = 0; i < len; ++i)
        {
            if (str[i] == '.')
            {
                return i;
            }
        }
        return -1;
    }

    static void DeleteUniformBuffers(OpenGLContext* context, OpenGLProgram* program)
    {
        for (uint32_t i = 0; i < program->m_UniformBuffers.Size(); ++i)
        {
            OpenGLScratchUniformBuffer& buffer = program->m_UniformBuffers[i];
            // Unused shader blocks never allocate an OpenGL handle.
            if (buffer.m_BlockMemory)
            {
                GLuint id = GetGLHandle(context, buffer.m_Id);
                glDeleteBuffersARB(1, &id);
                CleanupGLHandle(context, buffer.m_Id);
                delete[] buffer.m_BlockMemory;
                buffer.m_BlockMemory = 0;
            }
            buffer.m_Indices.SetCapacity(0);
            buffer.m_Offsets.SetCapacity(0);
        }
        program->m_UniformBuffers.SetSize(0);
    }

    static void BuildUniformBuffers(OpenGLContext* context, OpenGLProgram* program)
    {
        uint32_t num_ubos = program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers.Size();
        uint32_t ubo_binding = 0;
        program->m_UniformBuffers.SetCapacity(num_ubos);
        program->m_UniformBuffers.SetSize(num_ubos);

        if (num_ubos)
            memset(program->m_UniformBuffers.Begin(), 0, sizeof(OpenGLScratchUniformBuffer) * num_ubos);

        uint32_t num_uniform_buffers = program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers.Size();
        for (uint32_t j = 0; j < num_uniform_buffers; ++j)
        {
            ShaderResourceBinding& res = program->m_BaseProgram.m_ShaderMeta.m_UniformBuffers[j];

            GLuint program_handle = GetGLHandle(context, program->m_Id);
            GLuint blockIndex = glGetUniformBlockIndex(program_handle, res.m_Name);
            CHECK_GL_ERROR;

            if (blockIndex == GL_INVALID_INDEX)
            {
                continue;
            }

            ProgramResourceBinding& pgm_res = program->m_BaseProgram.m_ResourceBindings[res.m_Set][res.m_Binding];

            GLint blockSize = 0;
            glGetActiveUniformBlockiv(program_handle, blockIndex, GL_UNIFORM_BLOCK_DATA_SIZE, &blockSize);
            CHECK_GL_ERROR;

            GLint activeUniforms = 0;
            glGetActiveUniformBlockiv(program_handle, blockIndex, GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS, &activeUniforms);
            CHECK_GL_ERROR;

            // WebGL reports block 0 and writes no sizes if the context gets lost meanwhile
            if (blockSize == 0 || activeUniforms == 0)
            {
                continue;
            }

            OpenGLScratchUniformBuffer& ubo = program->m_UniformBuffers[blockIndex];
            ubo.m_Indices.SetCapacity(activeUniforms);
            ubo.m_Indices.SetSize(activeUniforms);
            ubo.m_Offsets.SetCapacity(activeUniforms);
            ubo.m_Offsets.SetSize(activeUniforms);
            ubo.m_Layout          = (UniformBufferLayout*) pgm_res.m_BindingUserData;
            ubo.m_BindPoint       = ubo_binding++;
            ubo.m_BlockSize       = blockSize;
            ubo.m_ActiveUniforms  = activeUniforms;
            ubo.m_ResourceBinding = res.m_Binding;
            ubo.m_ResourceSet     = res.m_Set;
            ubo.m_BlockMemory     = new uint8_t[ubo.m_BlockSize];
            memset(ubo.m_BlockMemory, 0, ubo.m_BlockSize);

            glGetActiveUniformBlockiv(program_handle, blockIndex, GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES, ubo.m_Indices.Begin());
            CHECK_GL_ERROR;
            glGetActiveUniformsiv(program_handle, activeUniforms, (GLuint*) ubo.m_Indices.Begin(), GL_UNIFORM_OFFSET, ubo.m_Offsets.Begin());
            CHECK_GL_ERROR;

            // Create a handle for the UBO and link it to the program
            GLuint buffer_handle = 0;
            glGenBuffers(1, &buffer_handle);
            ubo.m_Id = AddNewGLHandle(context, buffer_handle);
            CHECK_GL_ERROR;
            glBindBuffer(GL_UNIFORM_BUFFER, buffer_handle);
            CHECK_GL_ERROR;

            glBufferData(GL_UNIFORM_BUFFER, blockSize, ubo.m_BlockMemory, GL_STATIC_DRAW);
            CHECK_GL_ERROR;

            glBindBufferBase(GL_UNIFORM_BUFFER, ubo.m_BindPoint, buffer_handle);
            CHECK_GL_ERROR;
            glUniformBlockBinding(program_handle, blockIndex, ubo.m_BindPoint);
            CHECK_GL_ERROR;
            glBindBuffer(GL_UNIFORM_BUFFER, 0);
            CHECK_GL_ERROR;
        }
    }

    struct BuildCanonicalPathsCallbackContext
    {
        struct PathPointers
        {
            uint32_t m_OffsetCanonicalName     : 31;
            uint32_t m_OffsetCanonicalNameUsed : 1;
            uint32_t m_OffsetNamespace         : 31;
            uint32_t m_OffsetNamespaceUsed     : 1;
            uint32_t m_OffsetInstanceName      : 31;
            uint32_t m_OffsetInstanceNameUsed  : 1;
        };

        char* CanonicalName(uint32_t i)
        {
            if (!m_Paths[i].m_OffsetCanonicalNameUsed)
            {
                return 0;
            }
            return m_Buffer.Begin() + m_Paths[i].m_OffsetCanonicalName;
        }
        char* Namespace(uint32_t i)
        {
            if (!m_Paths[i].m_OffsetNamespaceUsed)
            {
                return 0;
            }
            return m_Buffer.Begin() + m_Paths[i].m_OffsetNamespace;
        }
        char* InstanceName(uint32_t i)
        {
            if (!m_Paths[i].m_OffsetInstanceNameUsed)
            {
                return 0;
            }
            return m_Buffer.Begin() + m_Paths[i].m_OffsetInstanceName;
        }

        dmArray<char>         m_Buffer;
        dmArray<PathPointers> m_Paths;
    };

    static void BuildCanonicalPathsCallback(const CreateUniformLeafMembersCallbackParams& params, void* user_data)
    {
        BuildCanonicalPathsCallbackContext* context = (BuildCanonicalPathsCallbackContext*) user_data;

        BuildCanonicalPathsCallbackContext::PathPointers path_pointers = {};

        uint32_t increase_bytes        = 0;
        uint32_t canonical_name_length = 0;
        uint32_t namespace_length      = 0;
        uint32_t instance_name_length  = 0;

        if (params.m_CanonicalName)
        {
            canonical_name_length = strlen(params.m_CanonicalName);
            increase_bytes += canonical_name_length + 1;
        }
        if (params.m_Namespace)
        {
            namespace_length = strlen(params.m_Namespace);
            increase_bytes += namespace_length + 1;
        }
        if (params.m_InstanceName)
        {
            instance_name_length = strlen(params.m_InstanceName);
            increase_bytes += instance_name_length + 1;
        }

        context->m_Buffer.OffsetCapacity(increase_bytes);
        uint32_t buffer_offset = context->m_Buffer.Size();

        char* write_ptr   = context->m_Buffer.Begin() + buffer_offset;
        char* write_begin = write_ptr;

        if (params.m_CanonicalName)
        {
            memcpy(write_ptr, params.m_CanonicalName, canonical_name_length);
            path_pointers.m_OffsetCanonicalName     = buffer_offset + write_ptr - write_begin;
            path_pointers.m_OffsetCanonicalNameUsed = 1;
            write_ptr[canonical_name_length]        = 0;
            write_ptr                              += canonical_name_length + 1;
        }
        if (params.m_Namespace)
        {
            memcpy(write_ptr, params.m_Namespace, namespace_length);
            path_pointers.m_OffsetNamespace     = buffer_offset + write_ptr - write_begin;
            path_pointers.m_OffsetNamespaceUsed = 1;
            write_ptr[namespace_length]         = 0;
            write_ptr                          += namespace_length + 1;
        }
        if (params.m_InstanceName)
        {
            memcpy(write_ptr, params.m_InstanceName, instance_name_length);
            path_pointers.m_OffsetInstanceName     = buffer_offset + write_ptr - write_begin;
            path_pointers.m_OffsetInstanceNameUsed = 1;
            write_ptr[instance_name_length]        = 0;
            write_ptr                             += instance_name_length + 1;
        }

        context->m_Buffer.SetSize(context->m_Buffer.Capacity());

        context->m_Paths.OffsetCapacity(1);
        context->m_Paths.Push(path_pointers);
    }

    // Create a canonical path for all leaf members in uniform buffers, e.g:
    //
    // Case 1:
    // struct PBRMaterial
    // {
    //     float metallic;
    //     float roughness;
    //     ...
    // };
    // uniform fs_uniforms {
    //     PBRMaterial material;
    // };
    // member 0: fs_uniforms.material.metallic;
    // member 1: fs_uniforms.material.roughness;
    //
    // Case 2:
    // We have the same, but we also use an "instance member" to rename the uniform (will also be useful later for arrayed uniforms):
    // uniform fs_uniforms {
    //     PBRMaterial material;
    // } my_material;
    // member 0: my_material.material.metallic;
    // member 1: my_material.material.roughness;
    static char* GetConstructedCanonicalName(BuildCanonicalPathsCallbackContext& context, char* str, uint32_t str_len, char* canonical_name_buffer, uint32_t canonical_name_buffer_len)
    {
        int namespace_end = FindNamespace(str, str_len);
        if (namespace_end == -1)
        {
            // Texture uniforms doesn't have namespaces
            return str;
        }

        memcpy(canonical_name_buffer, str, namespace_end);
        canonical_name_buffer[namespace_end] = 0;

        for (int i = 0; i < context.m_Paths.Size(); ++i)
        {
            // These should be null-terminated
            char* namespace_path = context.Namespace(i);

            if (namespace_path && strcmp(namespace_path, canonical_name_buffer) == 0)
            {
                // Matching namespace found
                char* canonical_name = context.CanonicalName(i);
                assert(canonical_name);

                char* str_without_namespace = str + namespace_end + 1;

                // Found a match, we now write either the name without the namespace,
                // or the instance + name without namespace
                if (strcmp(canonical_name, str_without_namespace) == 0)
                {
                    char* instance_name = context.InstanceName(i);
                    char* write_ptr = canonical_name_buffer;

                    if (instance_name && instance_name[0] != 0)
                    {
                        uint32_t instance_name_len = strlen(instance_name);
                        memcpy(write_ptr, instance_name, instance_name_len);
                        write_ptr[instance_name_len] = '.';
                        write_ptr += instance_name_len + 1;
                    }

                    uint32_t canonical_name_len = strlen(canonical_name);
                    memcpy(write_ptr, canonical_name, canonical_name_len);
                    write_ptr[canonical_name_len] = 0;
                    return canonical_name_buffer;
                }
            }
        }

        return str;
    }

    static void OpenGLBuildUniforms(OpenGLContext* context, OpenGLProgram* program, OpenGLShader** shaders, uint32_t num_shaders)
    {
        if (context->m_IsGles3Version)
        {
            BuildUniformBuffers(context, program);
        }

        char uniform_name_buffer[256];
        char canonical_name_buffer[256];

        GLint num_uniforms;
        GLuint program_handle = GetGLHandle(context, program->m_Id);
        glGetProgramiv(program_handle, GL_ACTIVE_UNIFORMS, &num_uniforms);
        CHECK_GL_ERROR;

        // The OpenGL reflect will not return the instance name of a uniform block,
        // so we need to look at the reflection data to get the actual canonical path for a uniform.
        // I.e, if a uniform is specified as:
        //
        // uniform fs_uniforms {
        //     PBRMaterial material;
        // } my_material;
        //
        // OpenGL will yield the following binding:
        // fs_uniforms.material
        //
        // But what we actually want is:
        // my_material.material

        const bool prepend_instance_name = false;

        // Create a list of all canonical leaf paths from reflected uniforms
        BuildCanonicalPathsCallbackContext canonical_paths_ctx;
        IterateUniforms(&program->m_BaseProgram, prepend_instance_name, BuildCanonicalPathsCallback, &canonical_paths_ctx);

        program->m_BaseProgram.m_Uniforms.SetCapacity(num_uniforms);
        program->m_BaseProgram.m_Uniforms.SetSize(num_uniforms);

        for (int i = 0; i < num_uniforms; ++i)
        {
            // WebGL writes nothing here if the context gets lost meanwhile
            GLint uniform_size          = 0;
            GLenum uniform_type         = 0;
            GLsizei uniform_name_length = 0;
            uniform_name_buffer[0]      = 0;
            glGetActiveUniform(program_handle, i,
                sizeof(uniform_name_buffer),
                &uniform_name_length,
                &uniform_size,
                &uniform_type,
                uniform_name_buffer);
            CHECK_GL_ERROR;

            GLint uniform_block_index = -1;
            if (context->m_IsGles3Version)
            {
                glGetActiveUniformsiv(program_handle, 1, (GLuint*)&i, GL_UNIFORM_BLOCK_INDEX, &uniform_block_index);
            }

            HUniformLocation uniform_location = INVALID_UNIFORM_LOCATION;

            if (uniform_block_index != -1)
            {
                OpenGLScratchUniformBuffer& ubo = program->m_UniformBuffers[uniform_block_index];
                uint32_t uniform_member_index = 0;

                for (int j = 0; j < ubo.m_Indices.Size(); ++j)
                {
                    if (ubo.m_Indices[j] == i)
                    {
                        uniform_member_index = j;
                        break;
                    }
                }
                uniform_location = ((uint64_t) 1) << 32 | uniform_member_index << 16 | uniform_block_index;
            }
            else
            {
                uniform_location = (HUniformLocation) glGetUniformLocation(program_handle, uniform_name_buffer);
            }

            char* uniform_name = GetBaseUniformName(uniform_name_buffer, uniform_name_length, uniform_block_index == -1);
            uniform_name_length = strlen(uniform_name);

            // These are temporary strings, we need copies of them.
            char* canonical_name = GetConstructedCanonicalName(canonical_paths_ctx, uniform_name, uniform_name_length, canonical_name_buffer, sizeof(canonical_name_buffer));
            assert(canonical_name != 0);

            Uniform& uniform   = program->m_BaseProgram.m_Uniforms[i];
            uniform.m_Name     = strdup(canonical_name);
            uniform.m_NameHash = dmHashString64(canonical_name);
            uniform.m_Location = uniform_location;
            uniform.m_Count    = uniform_size;
            uniform.m_Type     = GetGraphicsType(uniform_type);

        #if 0
            dmLogInfo("  Uniform[%d]: full-name: %s, canonical-name: %s", i, uniform_name_buffer, canonical_name);
        #endif

            // JG: Original code did this, but I'm not sure why.
            if (uniform.m_Location == -1)
            {
                // Clear error if uniform isn't found
                CLEAR_GL_ERROR
            }
        }
    }

    static inline void IncreaseModificationVersion(OpenGLContext* context)
    {
        ++context->m_ModificationVersion;
        context->m_ModificationVersion = dmMath::Max(0U, context->m_ModificationVersion);
    }

    static void SetProgramLinkError(HContext context, ShaderDesc* ddf, const char* driver_log, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!error_buffer || error_buffer_size == 0)
            return;

        const char* log = driver_log && driver_log[0] ? driver_log : "No linker log was provided by the graphics driver.";
        ShaderDesc::Shader* vertex_shader = 0;
        ShaderDesc::Shader* fragment_shader = 0;
        ShaderDesc::Shader* compute_shader = 0;
        GetShaderProgram(context, ddf, &vertex_shader, &fragment_shader, &compute_shader);
        if (compute_shader)
        {
            const char* language = GetShaderProgramLanguageLiteral(compute_shader->m_Language);
            const char* variant = GetShaderVariantName(compute_shader);
            if (ddf->m_ComputeProgram && ddf->m_ComputeProgram[0])
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to link shader program (compute '%s').\nVariant: %s (%s).\nError: %s", ddf->m_ComputeProgram, language, variant, log);
            else
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to link compute shader program.\nVariant: %s (%s).\nError: %s", language, variant, log);
        }
        else if (vertex_shader && fragment_shader)
        {
            const char* vertex_language = GetShaderProgramLanguageLiteral(vertex_shader->m_Language);
            const char* fragment_language = GetShaderProgramLanguageLiteral(fragment_shader->m_Language);
            const char* vertex_variant = GetShaderVariantName(vertex_shader);
            const char* fragment_variant = GetShaderVariantName(fragment_shader);
            if (ddf->m_VertexProgram && ddf->m_VertexProgram[0] && ddf->m_FragmentProgram && ddf->m_FragmentProgram[0])
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to link shader program (vertex '%s', fragment '%s').\nVariants: vertex %s (%s), fragment %s (%s).\nError: %s",
                    ddf->m_VertexProgram, ddf->m_FragmentProgram, vertex_language, vertex_variant, fragment_language, fragment_variant, log);
            else
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to link shader program.\nVariants: vertex %s (%s), fragment %s (%s).\nError: %s",
                    vertex_language, vertex_variant, fragment_language, fragment_variant, log);
        }
        else
        {
            dmSnPrintf(error_buffer, error_buffer_size, "Unable to link shader program.\nError: %s", log);
        }
    }

    static bool LinkProgram(HContext context, GLuint program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        glLinkProgram(program);

        GLint status;
        glGetProgramiv(program, GL_LINK_STATUS, &status);

        if (status == 0)
        {
            GLint log_length = 0;
            glGetProgramiv(program, GL_INFO_LOG_LENGTH, &log_length);
            char* log = 0;
            if (log_length > 0)
            {
                log = (char*) malloc(log_length + 1);
                GLsizei written = 0;
                glGetProgramInfoLog(program, log_length, &written, log);
                log[written] = 0;
            }
            SetProgramLinkError(context, ddf, log, error_buffer, error_buffer_size);
            free(log);
            return false;
        }
        return true;
    }

    static void CreateProgramResourceBindings(OpenGLProgram* program, ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT], OpenGLShader** shaders, uint32_t num_shaders)
    {
        ProgramResourceBindingsInfo binding_info = {};
        for (int i = 0; i < num_shaders; ++i)
        {
            FillProgramResourceBindings(&program->m_BaseProgram, bindings, 0, 0, binding_info);
        }
        program->m_BaseProgram.m_MaxSet     = binding_info.m_MaxSet;
        program->m_BaseProgram.m_MaxBinding = binding_info.m_MaxBinding;
    }

    static bool SetupGraphicsProgram(OpenGLContext* context, OpenGLProgram* program, OpenGLShader* vertex_shader, OpenGLShader* fragment_shader,
        ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!program || !vertex_shader || !fragment_shader)
        {
            if (error_buffer && error_buffer_size && error_buffer[0] == 0)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to create shader program: vertex or fragment shader is missing.");
            return false;
        }

        IncreaseModificationVersion(context);

        GLuint p = glCreateProgram();
        CHECK_GL_ERROR;
        if (p == 0)
        {
            if (error_buffer && error_buffer_size)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to create shader program.");
            return false;
        }

        GLuint vertex_id   = GetGLHandle(context, vertex_shader->m_Id);
        GLuint fragment_id = GetGLHandle(context, fragment_shader->m_Id);

        glAttachShader(p, vertex_id);
        CHECK_GL_ERROR;
        glAttachShader(p, fragment_id);
        CHECK_GL_ERROR;

        // For MRT bindings to work correctly on all platforms,
        // we need to specify output locations manually
#ifndef GL_ES_VERSION_2_0
        char buf[64] = {0};
        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            snprintf(buf, sizeof(buf), "%s_%d", BASE_OUTPUT_NAME, i);
            glBindFragDataLocation(p, i, buf);
        }
#endif

        if (!LinkProgram((HContext) context, p, ddf, error_buffer, error_buffer_size))
        {
            glDeleteProgram(p);
            CHECK_GL_ERROR;
            return false;
        }

        program->m_Id             = AddNewGLHandle(context, p);
        program->m_Language       = vertex_shader->m_Language;
        // Store the shader wrappers on the program (mirrors SetupComputeProgram). Without this,
        // OpenGLReloadProgram dereferences null pointers (both resolving to the same handle slot on
        // wasm, corrupting the reload) and OpenGLDeleteProgram leaks the shader objects.
        program->m_VertexShader   = vertex_shader;
        program->m_FragmentShader = fragment_shader;

        OpenGLShader* shaders[] = { vertex_shader, fragment_shader };

        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        CreateProgramResourceBindings(program, bindings, shaders, DM_ARRAY_SIZE(shaders));

        OpenGLBuildUniforms(context, program, shaders, DM_ARRAY_SIZE(shaders));
        BuildAttributes(program);
        return true;
    }

#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
    static bool SetupComputeProgram(OpenGLContext* context, OpenGLProgram* program, OpenGLShader* shader,
        ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!program || !shader)
        {
            if (error_buffer && error_buffer_size && error_buffer[0] == 0)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to create shader program: compute shader is missing.");
            return false;
        }

        IncreaseModificationVersion(context);

        GLuint p = glCreateProgram();
        CHECK_GL_ERROR;
        if (p == 0)
        {
            if (error_buffer && error_buffer_size)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to create shader program.");
            return false;
        }

        GLuint compute_shader_id = GetGLHandle(context, shader->m_Id);

        glAttachShader(p, compute_shader_id);
        CHECK_GL_ERROR;

        if (!LinkProgram((HContext) context, p, ddf, error_buffer, error_buffer_size))
        {
            glDeleteProgram(p);
            CHECK_GL_ERROR;
            return false;
        }

        program->m_Id            = AddNewGLHandle(context, p);
        program->m_Language      = shader->m_Language;

        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        CreateProgramResourceBindings(program, bindings, &shader, 1);
        OpenGLBuildUniforms(context, program, &shader, 1);
        return true;
    }
#endif

    static void DeleteShader(OpenGLContext* context, OpenGLShader* shader)
    {
        if (shader)
        {
            glDeleteShader(GetGLHandle(context, shader->m_Id));
            CHECK_GL_ERROR;
            CleanupGLHandle(context, shader->m_Id);
            delete shader;
        }
    }

    static void DeleteIncompleteProgram(OpenGLContext* context, OpenGLProgram* program, OpenGLShader* vertex_shader, OpenGLShader* fragment_shader, OpenGLShader* compute_shader)
    {
        DeleteShader(context, vertex_shader);
        DeleteShader(context, fragment_shader);
        DeleteShader(context, compute_shader);
        DestroyShaderMeta(program->m_BaseProgram.m_ShaderMeta);
        delete program;
    }

    static bool BuildStorageBufferBindings(OpenGLContext* context, OpenGLProgram* program, char* error_buffer, uint32_t error_buffer_size)
    {
        const dmArray<ShaderResourceBinding>& resources = program->m_BaseProgram.m_ShaderMeta.m_StorageBuffers;
        program->m_StorageBufferBindings.SetSize(0);
        program->m_StorageBufferBindings.SetCapacity(resources.Size());
        for (uint32_t i = 0; i < resources.Size(); ++i)
        {
            const uint32_t binding = GetStorageBufferBindingIndex(resources, i);
            if (!context->m_StorageBufferSupport || binding >= context->m_BaseContext.m_Limits.m_MaxStorageBuffersPerStage)
            {
                if (error_buffer && error_buffer_size)
                    dmSnPrintf(error_buffer, error_buffer_size, "Storage buffer binding %u exceeds the adapter's supported binding range.", binding);
                return false;
            }
            program->m_StorageBufferBindings.Push(binding);
        }
        return true;
    }

    static GLenum GetOpenGLAttributeType(ShaderDesc::ShaderDataType type)
    {
        switch (type)
        {
            case ShaderDesc::SHADER_TYPE_INT:   return GL_INT;
            case ShaderDesc::SHADER_TYPE_UINT:  return GL_UNSIGNED_INT;
            case ShaderDesc::SHADER_TYPE_VEC2:  return GL_FLOAT_VEC2;
            case ShaderDesc::SHADER_TYPE_VEC3:  return GL_FLOAT_VEC3;
            case ShaderDesc::SHADER_TYPE_VEC4:  return GL_FLOAT_VEC4;
            case ShaderDesc::SHADER_TYPE_MAT2:  return GL_FLOAT_MAT2;
            case ShaderDesc::SHADER_TYPE_MAT3:  return GL_FLOAT_MAT3;
            case ShaderDesc::SHADER_TYPE_MAT4:  return GL_FLOAT_MAT4;
            default:                            return GL_FLOAT;
        }
    }

    // Offset of text in the source from the offset start, or -1
    static int32_t FindText(const ShaderDesc::Shader* ddf, const char* text, uint32_t start)
    {
        const char* source = (const char*) ddf->m_Source.m_Data;
        uint32_t source_size = ddf->m_Source.m_Count;
        uint32_t text_size = strlen(text);
        for (uint32_t i = start; i + text_size <= source_size; ++i)
        {
            if (memcmp(source + i, text, text_size) == 0)
            {
                return (int32_t) i;
            }
        }
        return -1;
    }

    static bool ContainsText(const ShaderDesc::Shader* ddf, const char* text)
    {
        return FindText(ddf, text, 0) >= 0;
    }

    static bool IsIdentifierChar(char c)
    {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }

    // Reads the identifier at offset, skipping spaces before it; returns its length
    static uint32_t ReadIdentifier(const ShaderDesc::Shader* ddf, uint32_t* offset, const char** identifier)
    {
        const char* source = (const char*) ddf->m_Source.m_Data;
        uint32_t source_size = ddf->m_Source.m_Count;
        uint32_t i = *offset;
        while (i < source_size && (source[i] == ' ' || source[i] == '\t'))
        {
            ++i;
        }
        uint32_t begin = i;
        while (i < source_size && IsIdentifierChar(source[i]))
        {
            ++i;
        }
        *offset     = i;
        *identifier = source + begin;
        return i - begin;
    }

    // Without uniform buffers a block is a struct uniform of each stage that declares it, "uniform <Block> <name>;",
    // and the stages share it only when they name it alike (a block without an instance name gets an id per stage)
    static uint32_t CountPlainBlockUniforms(ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp, const char* block_name, uint8_t stage_flags)
    {
        dmArray<char> declaration;
        declaration.SetCapacity(strlen(block_name) + 16);
        declaration.SetSize(declaration.Capacity());
        dmSnPrintf(declaration.Begin(), declaration.Size(), "uniform %s ", block_name);

        const char* names[2] = {};
        uint32_t name_sizes[2] = {};
        uint32_t count = 0;
        ShaderDesc::Shader* stages[] = { ddf_vp, ddf_fp };
        const uint8_t stage_bits[] = { SHADER_STAGE_FLAG_VERTEX, SHADER_STAGE_FLAG_FRAGMENT };
        for (uint32_t s = 0; s < DM_ARRAY_SIZE(stages); ++s)
        {
            if (!(stage_flags & stage_bits[s]))
            {
                continue;
            }
            // The cross compiler may rename the block type (e.g. "a__b", or a reserved word), so a stage that uses
            // the block without a declaration found under its name counts as a copy of its own
            int32_t found = FindText(stages[s], declaration.Begin(), 0);
            const char* name = 0;
            uint32_t name_size = 0;
            if (found >= 0)
            {
                uint32_t offset = (uint32_t) found + strlen(declaration.Begin());
                name_size = ReadIdentifier(stages[s], &offset, &name);
            }
            if (name_size == 0)
            {
                ++count;
                continue;
            }
            bool known = false;
            for (uint32_t n = 0; n < count; ++n)
            {
                known |= name_sizes[n] == name_size && memcmp(names[n], name, name_size) == 0;
            }
            if (!known)
            {
                names[count]      = name;
                name_sizes[count] = name_size;
                ++count;
            }
        }
        return count;
    }

    // The type declared for the vertex input name after the keyword ("attribute" or "in"), or 0
    static GLenum FindDeclaredAttributeType(const ShaderDesc::Shader* ddf_vp, const char* keyword, const char* name)
    {
        static const struct { const char* m_Name; GLenum m_Type; } types[] = {
            { "float", GL_FLOAT }, { "vec2", GL_FLOAT_VEC2 }, { "vec3", GL_FLOAT_VEC3 }, { "vec4", GL_FLOAT_VEC4 },
            { "mat2", GL_FLOAT_MAT2 }, { "mat3", GL_FLOAT_MAT3 }, { "mat4", GL_FLOAT_MAT4 },
        };
        const char* source = (const char*) ddf_vp->m_Source.m_Data;
        uint32_t name_size = strlen(name);
        int32_t found = -1;
        while ((found = FindText(ddf_vp, keyword, found + 1)) >= 0)
        {
            if (found > 0 && IsIdentifierChar(source[found - 1]))
            {
                continue;
            }
            uint32_t offset = (uint32_t) found + strlen(keyword);
            const char* type;
            uint32_t type_size = ReadIdentifier(ddf_vp, &offset, &type);
            if ((type_size == 4 && memcmp(type, "lowp", 4) == 0) || (type_size == 7 && memcmp(type, "mediump", 7) == 0) ||
                (type_size == 5 && memcmp(type, "highp", 5) == 0))
            {
                type_size = ReadIdentifier(ddf_vp, &offset, &type);
            }
            const char* attribute_name;
            uint32_t attribute_name_size = ReadIdentifier(ddf_vp, &offset, &attribute_name);
            if (attribute_name_size != name_size || memcmp(attribute_name, name, name_size) != 0)
            {
                continue;
            }
            for (uint32_t t = 0; t < DM_ARRAY_SIZE(types); ++t)
            {
                if (strlen(types[t].m_Name) == type_size && memcmp(types[t].m_Name, type, type_size) == 0)
                {
                    return types[t].m_Type;
                }
            }
            return 0;
        }
        return 0;
    }

    // Without integer attributes the shaders declare "attribute <float type> <name>;", which the reflection doesn't
    // describe for integer inputs ("in" where GLSL ES 1.00 is emulated with a later GLSL version)
    static GLenum GetPlainAttributeType(const ShaderDesc::Shader* ddf_vp, const char* name, GLenum reflected_type)
    {
        GLenum type = FindDeclaredAttributeType(ddf_vp, "attribute ", name);
        if (!type)
        {
            type = FindDeclaredAttributeType(ddf_vp, "in ", name);
        }
        return type ? type : reflected_type;
    }

    // Without texture array support the shader variant samples a sampler per page instead, in the function it
    // generates for the array: "if (page_index == <page>) return texture2D(<name>_<page>, dm_texture_array_args.st);"
    // (see VariantTextureArrayFallback in bob). A user sampler named like a page isn't sampled there.
    static uint32_t GetTextureArrayFallbackPageCount(ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp, const char* name)
    {
        dmArray<char> lookup;
        lookup.SetCapacity(strlen(name) + 48);
        lookup.SetSize(lookup.Capacity());
        uint32_t pages = 0;
        for (;;)
        {
            dmSnPrintf(lookup.Begin(), lookup.Size(), "(%s_%u, dm_texture_array_args.st)", name, pages);
            if (!(ddf_vp->m_VariantTextureArray && ContainsText(ddf_vp, lookup.Begin())) &&
                !(ddf_fp->m_VariantTextureArray && ContainsText(ddf_fp, lookup.Begin())))
            {
                return pages;
            }
            ++pages;
        }
    }

    // The reflection describes textures and samplers apart, as some backends use them, while the GLSL program
    // combines them into the sampler uniform named after the texture
    static void CombinePlaceholderSamplers(OpenGLProgram* program, ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp)
    {
        dmArray<Uniform>& uniforms = program->m_BaseProgram.m_Uniforms;
        dmArray<Uniform> combined;
        combined.SetCapacity(uniforms.Size());
        for (uint32_t i = 0; i < uniforms.Size(); ++i)
        {
            Uniform uniform = uniforms[i];
            switch (uniform.m_Type)
            {
                case TYPE_SAMPLER:
                    free(uniform.m_Name);
                    continue;
                case TYPE_TEXTURE_2D:       uniform.m_Type = TYPE_SAMPLER_2D; break;
                case TYPE_TEXTURE_2D_ARRAY: uniform.m_Type = TYPE_SAMPLER_2D_ARRAY; break;
                case TYPE_TEXTURE_CUBE:     uniform.m_Type = TYPE_SAMPLER_CUBE; break;
                case TYPE_TEXTURE_3D:       uniform.m_Type = TYPE_SAMPLER_3D; break;
                case TYPE_TEXTURE_3D_ARRAY: uniform.m_Type = TYPE_SAMPLER_3D_ARRAY; break;
                default: break;
            }

            // A sampler array is one uniform with an element per texture
            const ProgramResourceBinding& binding = program->m_BaseProgram.m_ResourceBindings[uniform.m_Location & 0xffff][(uniform.m_Location >> 16) & 0xffff];
            if (binding.m_Res && binding.m_Res->m_BindingFamily == BINDING_FAMILY_TEXTURE)
            {
                uniform.m_Count = dmMath::Max((uint32_t) 1, (uint32_t) binding.m_Res->m_ElementCount);
            }

            uint32_t pages = uniform.m_Type == TYPE_SAMPLER_2D_ARRAY ? GetTextureArrayFallbackPageCount(ddf_vp, ddf_fp, uniform.m_Name) : 0;
            if (pages == 0)
            {
                combined.OffsetCapacity(1);
                combined.Push(uniform);
                continue;
            }

            combined.OffsetCapacity(pages);
            dmArray<char> page_name;
            page_name.SetCapacity(strlen(uniform.m_Name) + 16);
            page_name.SetSize(page_name.Capacity());
            for (uint32_t page = 0; page < pages; ++page)
            {
                dmSnPrintf(page_name.Begin(), page_name.Size(), "%s_%u", uniform.m_Name, page);
                Uniform page_uniform = uniform;
                page_uniform.m_Name     = strdup(page_name.Begin());
                page_uniform.m_NameHash = dmHashString64(page_name.Begin());
                page_uniform.m_Type     = TYPE_SAMPLER_2D;
                combined.Push(page_uniform);
            }
            free(uniform.m_Name);
        }
        uniforms.Swap(combined);
    }

    static OpenGLShader* NewPlaceholderShader(OpenGLContext* context, ShaderDesc::Shader* ddf, ShaderStageFlag stage)
    {
        OpenGLShader* shader = new OpenGLShader();
        shader->m_Id         = AddNewGLHandle(context, 0);
        shader->m_Language   = ddf->m_Language;
        shader->m_Stage      = stage;
        return shader;
    }

    // A lost context can't compile or link, and WebGL hands out no objects then. The program is described from
    // the shader reflection instead, so that materials created from it get all their constants, samplers and
    // attributes. Its reload after the restore creates the GL objects and the actual uniform locations.
    static void DescribePlaceholderProgram(OpenGLContext* context, OpenGLProgram* program, ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp)
    {
        IncreaseModificationVersion(context);

        program->m_LinkedGeneration = context->m_GLHandlesGeneration - 1;

        OpenGLShader* shaders[] = { program->m_VertexShader, program->m_FragmentShader };
        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        CreateProgramResourceBindings(program, bindings, shaders, DM_ARRAY_SIZE(shaders));
        // Named like the linked program names them, with the instance name of a named uniform block
        BuildUniforms(&program->m_BaseProgram, true, true);
        CombinePlaceholderSamplers(program, ddf_vp, ddf_fp);
        if (!context->m_IsGles3Version)
        {
            // Without uniform buffers the shaders declare the blocks as plain uniforms, one per stage that names it
            // differently and per array element, and the linked program reports their members by the name after the
            // last '.'
            dmArray<Uniform>& uniforms = program->m_BaseProgram.m_Uniforms;
            uint32_t uniform_count = uniforms.Size();
            for (uint32_t i = 0; i < uniform_count; ++i)
            {
                const ProgramResourceBinding& binding = program->m_BaseProgram.m_ResourceBindings[uniforms[i].m_Location & 0xffff][(uniforms[i].m_Location >> 16) & 0xffff];
                if (!binding.m_Res || binding.m_Res->m_BindingFamily != BINDING_FAMILY_UNIFORM_BUFFER)
                {
                    continue;
                }
                uint32_t copies = dmMath::Max(1u, CountPlainBlockUniforms(ddf_vp, ddf_fp, binding.m_Res->m_Name, binding.m_Res->m_StageFlags)) *
                                  dmMath::Max(1u, (uint32_t) binding.m_Res->m_ElementCount);
                for (uint32_t c = 1; c < copies; ++c)
                {
                    Uniform copy = uniforms[i];
                    copy.m_Name = strdup(uniforms[i].m_Name);
                    uniforms.OffsetCapacity(1);
                    uniforms.Push(copy);
                }
            }

            for (uint32_t i = 0; i < uniforms.Size(); ++i)
            {
                char* name = strdup(GetBaseUniformName(uniforms[i].m_Name, strlen(uniforms[i].m_Name), true));
                free(uniforms[i].m_Name);
                uniforms[i].m_Name     = name;
                uniforms[i].m_NameHash = dmHashString64(name);
            }
        }

        const dmArray<ShaderResourceBinding>& inputs = program->m_BaseProgram.m_ShaderMeta.m_Inputs;
        program->m_Attributes.SetSize(0);
        program->m_Attributes.SetCapacity(inputs.Size());
        for (uint32_t i = 0; i < inputs.Size(); ++i)
        {
            if (!(inputs[i].m_StageFlags & SHADER_STAGE_FLAG_VERTEX))
            {
                continue;
            }
            OpenGLVertexAttribute attr = {};
            attr.m_NameHash = inputs[i].m_NameHash;
            attr.m_Location = -1;
            attr.m_Count    = 1;
            attr.m_Type     = GetOpenGLAttributeType(inputs[i].m_Type.m_ShaderType);
            if (!context->m_IsGles3Version && (attr.m_Type == GL_INT || attr.m_Type == GL_UNSIGNED_INT))
            {
                attr.m_Type = GetPlainAttributeType(ddf_vp, inputs[i].m_Name, attr.m_Type);
            }
            program->m_Attributes.Push(attr);
        }
    }

    static void SetupPlaceholderProgram(OpenGLContext* context, OpenGLProgram* program, ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp)
    {
        program->m_VertexShader   = NewPlaceholderShader(context, ddf_vp, SHADER_STAGE_FLAG_VERTEX);
        program->m_FragmentShader = NewPlaceholderShader(context, ddf_fp, SHADER_STAGE_FLAG_FRAGMENT);
        program->m_Id             = AddNewGLHandle(context, 0);
        program->m_Language       = ddf_vp->m_Language;
        DescribePlaceholderProgram(context, program, ddf_vp, ddf_fp);
    }

    static HProgram CreateProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        OpenGLContext* context = (OpenGLContext*) _context;
#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
        // GLES may expose more indexed bindings than a single compute shader can use.
        if (ddf_cp && ddf->m_Reflection.m_StorageBuffers.m_Count > (uint32_t) OpenGLGetInteger(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS))
        {
            if (error_buffer && error_buffer_size)
            {
                dmSnPrintf(error_buffer, error_buffer_size, "Too many storage buffers for the compute shader.");
            }

            return 0;
        }
#endif

        OpenGLProgram* program = new OpenGLProgram();

        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);

        if (!BuildStorageBufferBindings(context, program, error_buffer, error_buffer_size))
        {
            DeleteIncompleteProgram(context, program, 0, 0, 0);
            return 0;
        }

        if (ddf_cp)
        {
        #ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
            OpenGLShader* compute_shader = CreateShader(_context, DMGRAPHICS_TYPE_COMPUTE_SHADER, ddf_cp, ddf->m_ComputeProgram, error_buffer, error_buffer_size);
            if (!compute_shader)
            {
                DeleteIncompleteProgram(context, program, 0, 0, 0);
                return 0;
            }
            if (!SetupComputeProgram(context, program, compute_shader, ddf, error_buffer, error_buffer_size))
            {
                DeleteIncompleteProgram(context, program, 0, 0, compute_shader);
                return 0;
            }
            program->m_ComputeShader    = compute_shader;
            program->m_LinkedGeneration = context->m_GLHandlesGeneration;
        #else
            if (error_buffer && error_buffer_size)
                dmSnPrintf(error_buffer, error_buffer_size, "Compute Shaders are not supported for OpenGL on this platform.");
            DeleteIncompleteProgram(context, program, 0, 0, 0);
            return 0;
        #endif
        }
        else if (context->m_BaseContext.m_ContextLost || IsNativeContextLost())
        {
            SetupPlaceholderProgram(context, program, ddf_vp, ddf_fp);
        }
        else
        {
            OpenGLShader* vertex_shader = CreateShader(_context, GL_VERTEX_SHADER, ddf_vp, ddf->m_VertexProgram, error_buffer, error_buffer_size);
            if (!vertex_shader)
            {
                DeleteIncompleteProgram(context, program, 0, 0, 0);
                return 0;
            }

            OpenGLShader* fragment_shader = CreateShader(_context, GL_FRAGMENT_SHADER, ddf_fp, ddf->m_FragmentProgram, error_buffer, error_buffer_size);
            if (!fragment_shader)
            {
                DeleteIncompleteProgram(context, program, vertex_shader, 0, 0);
                return 0;
            }

            if (!SetupGraphicsProgram(context, program, vertex_shader, fragment_shader, ddf, error_buffer, error_buffer_size))
            {
                DeleteIncompleteProgram(context, program, vertex_shader, fragment_shader, 0);
                return 0;
            }
            program->m_VertexShader     = vertex_shader;
            program->m_FragmentShader   = fragment_shader;
            program->m_LinkedGeneration = context->m_GLHandlesGeneration;
        }

        return (HProgram) program;
    }

    static HProgram OpenGLNewProgram(HContext _context, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        const bool lost  = IsNativeContextLost();
        HProgram program = CreateProgram(_context, ddf, error_buffer, error_buffer_size);
        if (!lost && IsNativeContextLost())
        {
            // The context got lost meanwhile, so the program failed to build or lacks what was queried after the loss
            if (program)
            {
                DeleteProgram(_context, program);
            }
            if (error_buffer && error_buffer_size)
            {
                error_buffer[0] = 0;
            }
            program = CreateProgram(_context, ddf, error_buffer, error_buffer_size);
        }
        return program;
    }

    static bool TryCompileShader(GLuint shader, GLenum type, ShaderDesc::Shader* ddf_shader, const char* source_path, char* error_buffer, uint32_t error_buffer_size)
    {
        if (shader == 0)
        {
            SetShaderCreateError(type, ddf_shader, source_path, error_buffer, error_buffer_size);
            return false;
        }

        GLint size = ddf_shader->m_Source.m_Count;
        glShaderSource(shader, 1, (const GLchar**) &ddf_shader->m_Source.m_Data, &size);
        CHECK_GL_ERROR;
        glCompileShader(shader);
        CHECK_GL_ERROR;

        GLint status;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &status);
        if (status == 0)
        {
            GLint log_length = 0;
            glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &log_length);
            char* log = 0;
            if (log_length > 0)
            {
                log = (char*) malloc(log_length + 1);
                GLsizei written = 0;
                glGetShaderInfoLog(shader, log_length, &written, log);
                log[written] = 0;
            }
            SetShaderCompileError(type, ddf_shader, source_path, log, error_buffer, error_buffer_size);
            free(log);
            CHECK_GL_ERROR;
            return false;
        }

        return true;
    }

    static bool TryLinkProgram(HContext context, GLuint* ids, int num_ids, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        GLuint tmp_program = glCreateProgram();
        CHECK_GL_ERROR;
        if (tmp_program == 0)
        {
            if (error_buffer && error_buffer_size)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to create shader program.");
            return false;
        }

        for (int i = 0; i < num_ids; ++i)
        {
            glAttachShader(tmp_program, ids[i]);
            CHECK_GL_ERROR;
        }

        bool success = LinkProgram(context, tmp_program, ddf, error_buffer, error_buffer_size);
        glDeleteProgram(tmp_program);

        return success;
    }

    static bool ReloadShader(OpenGLContext* context, OpenGLShader* shader, ShaderDesc::Shader* ddf, GLenum type, const char* source_path, char* error_buffer, uint32_t error_buffer_size)
    {
        if (!shader || !ddf)
        {
            if (error_buffer && error_buffer_size)
                dmSnPrintf(error_buffer, error_buffer_size, "Unable to reload %s shader: shader is missing.", GetShaderStageName(type));
            return false;
        }

        GLuint tmp_shader = glCreateShader(type);
        bool success = TryCompileShader(tmp_shader, type, ddf, source_path, error_buffer, error_buffer_size);
        if (tmp_shader)
            glDeleteShader(tmp_shader);
        CHECK_GL_ERROR;

        if (success)
        {
            GLuint id = GetGLHandle(context, shader->m_Id);
            if (id == 0)
            {
                // Context was lost: regenerate the shader object into the same slot before recompiling.
                id = glCreateShader(type);
                SetGLHandle(context, shader->m_Id, id);
            }
            // Compile into the real object and verify the status: a silent failure here would only
            // surface later as an unlinkable program (e.g. when the object's stage type does not
            // match the source).
            success = TryCompileShader(id, type, ddf, source_path, error_buffer, error_buffer_size);
        }
        return success;
    }

    // If the program's GL object was invalidated by a context loss, recreate it into the SAME handle
    // slot and reattach the (already recompiled) shaders, so the engine-visible HProgram stays stable.
    // Fragment data locations must be bound before linking, so they are set here for graphics programs.
    static void EnsureGLProgram(OpenGLContext* context, OpenGLProgram* program, OpenGLShader** shaders, uint32_t num_shaders, bool bind_frag_data)
    {
        if (GetGLHandle(context, program->m_Id) != 0)
        {
            return;
        }

        GLuint p = glCreateProgram();
        for (uint32_t i = 0; i < num_shaders; ++i)
        {
            glAttachShader(p, GetGLHandle(context, shaders[i]->m_Id));
            CHECK_GL_ERROR;
        }

#ifndef GL_ES_VERSION_2_0
        if (bind_frag_data)
        {
            char buf[64] = {0};
            for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                snprintf(buf, sizeof(buf), "%s_%d", BASE_OUTPUT_NAME, i);
                glBindFragDataLocation(p, i, buf);
            }
        }
#else
        (void) bind_frag_data;
#endif

        SetGLHandle(context, program->m_Id, p);
    }

    static bool RelinkProgram(HContext _context, OpenGLProgram* program, ShaderDesc* ddf, ShaderDesc::Shader* ddf_vp, ShaderDesc::Shader* ddf_fp, ShaderDesc::Shader* ddf_cp, char* error_buffer, uint32_t error_buffer_size)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        // The shared ReloadProgram entry point destroys the previous reflection.
        // Rebuild it together with the GL mapping before using the new shaders.
        CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
        if (!BuildStorageBufferBindings(context, program, error_buffer, error_buffer_size))
            return false;

        if (ddf_cp)
        {
            if (!ReloadShader(context, program->m_ComputeShader, ddf_cp, DMGRAPHICS_TYPE_COMPUTE_SHADER, ddf->m_ComputeProgram, error_buffer, error_buffer_size))
            {
                return false;
            }

            GLuint id = GetGLHandle(context, program->m_ComputeShader->m_Id);

            if (!TryLinkProgram(_context, &id, 1, ddf, error_buffer, error_buffer_size))
            {
                return false;
            }

            OpenGLShader* compute_shaders[] = { program->m_ComputeShader };
            EnsureGLProgram(context, program, compute_shaders, 1, false);

            glLinkProgram(GetGLHandle(context, program->m_Id));
            CHECK_GL_ERROR;
        }
        else
        {
            if (!ReloadShader(context, program->m_VertexShader, ddf_vp, GL_VERTEX_SHADER, ddf->m_VertexProgram, error_buffer, error_buffer_size))
            {
                return false;
            }
            if (!ReloadShader(context, program->m_FragmentShader, ddf_fp, GL_FRAGMENT_SHADER, ddf->m_FragmentProgram, error_buffer, error_buffer_size))
            {
                return false;
            }

            GLuint ids[] = {
                GetGLHandle(context, program->m_VertexShader->m_Id),
                GetGLHandle(context, program->m_FragmentShader->m_Id)
            };

            if (!TryLinkProgram(_context, ids, 2, ddf, error_buffer, error_buffer_size))
            {
                return false;
            }

            OpenGLShader* graphics_shaders[] = { program->m_VertexShader, program->m_FragmentShader };
            EnsureGLProgram(context, program, graphics_shaders, 2, true);

            glLinkProgram(GetGLHandle(context, program->m_Id));
            CHECK_GL_ERROR;

            BuildAttributes(program);
        }

        DeleteUniformBuffers(context, program);
        OpenGLShader* shaders[] = { program->m_VertexShader, program->m_FragmentShader };
        ResourceBindingDesc bindings[MAX_SET_COUNT][MAX_BINDINGS_PER_SET_COUNT] = {};
        OpenGLShader** active_shaders = ddf_cp ? &program->m_ComputeShader : shaders;
        const uint32_t shader_count = ddf_cp ? 1 : 2;
        CreateProgramResourceBindings(program, bindings, active_shaders, shader_count);
        OpenGLBuildUniforms(context, program, active_shaders, shader_count);
        memset(program->m_TextureUnitTypes, 0, sizeof(program->m_TextureUnitTypes));
        program->m_LinkedGeneration = context->m_GLHandlesGeneration;
        // The program keeps its pointer, so vertex declarations bound to it must look up the new attribute locations
        IncreaseModificationVersion(context);
        return true;
    }

    static bool OpenGLReloadProgram(HContext _context, HProgram _program, ShaderDesc* ddf, char* error_buffer, uint32_t error_buffer_size)
    {
        ShaderDesc::Shader* ddf_vp = 0x0;
        ShaderDesc::Shader* ddf_fp = 0x0;
        ShaderDesc::Shader* ddf_cp = 0x0;

        if (!GetShaderProgram(_context, ddf, &ddf_vp, &ddf_fp, &ddf_cp))
        {
            return 0;
        }

        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLProgram* program = (OpenGLProgram*) _program;

        bool result = RelinkProgram(_context, program, ddf, ddf_vp, ddf_fp, ddf_cp, error_buffer, error_buffer_size);
        if (!ddf_cp && IsNativeContextLost())
        {
            // Lost before or during the reload. Materials can be created from the program until the next one.
            DestroyProgram(&program->m_BaseProgram);
            DeleteUniformBuffers(context, program);
            CreateShaderMeta(&ddf->m_Reflection, &program->m_BaseProgram);
            DescribePlaceholderProgram(context, program, ddf_vp, ddf_fp);
            return true;
        }
        return result;
    }

    static void OpenGLDeleteProgram(HContext _context, HProgram program)
    {
        OpenGLProgram* program_ptr = (OpenGLProgram*) program;
        OpenGLContext* context = (OpenGLContext*) _context;

        glDeleteProgram(GetGLHandle(context, program_ptr->m_Id));
        CleanupGLHandle(context, program_ptr->m_Id);

        DeleteShader(context, program_ptr->m_VertexShader);
        DeleteShader(context, program_ptr->m_FragmentShader);
        DeleteShader(context, program_ptr->m_ComputeShader);

        DeleteUniformBuffers(context, program_ptr);

        delete program_ptr;
    }

    static ShaderDesc::Language OpenGLGetProgramLanguage(HProgram program)
    {
        return ((OpenGLProgram*) program)->m_Language;
    }

    static bool OpenGLIsShaderLanguageSupported(HContext _context, ShaderDesc::Language language, ShaderDesc::ShaderType shader_type)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        if (shader_type == ShaderDesc::SHADER_TYPE_COMPUTE)
        {
            return context->m_ComputeSupport && language == (context->m_IsShaderLanguageGles ? ShaderDesc::LANGUAGE_GLES_SM300 : ShaderDesc::LANGUAGE_GLSL_SM430);
        }
        if (context->m_IsShaderLanguageGles) // 0 == glsl, 1 == gles
        {
            if (context->m_IsGles3Version)
            {
                return language == ShaderDesc::LANGUAGE_GLES_SM300;
            }
            return language == ShaderDesc::LANGUAGE_GLES_SM100;
        }
        if (language == ShaderDesc::LANGUAGE_GLSL_SM430)
            return context->m_StorageBufferSupport;
        return language == ShaderDesc::LANGUAGE_GLSL_SM330;
    }

    static void OpenGLEnableProgram(HContext _context, HProgram _program)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLProgram* program = (OpenGLProgram*) _program;
        context->m_CurrentProgram = program;
        glUseProgram(GetGLHandle(context, program->m_Id));
        CHECK_GL_ERROR;
    }

    static void OpenGLDisableProgram(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        context->m_CurrentProgram = 0;
        glUseProgram(0);
        CHECK_GL_ERROR;
    }

    static uint32_t OpenGLGetAttributeCount(HProgram prog)
    {
        assert(prog);
        OpenGLProgram* program_ptr = (OpenGLProgram*) prog;
        return program_ptr->m_Attributes.Size();
    }

    static uint32_t GetElementCount(GLenum type)
    {
        switch(type)
        {
            case GL_FLOAT:        return 1;
            case GL_FLOAT_VEC2:   return 2;
            case GL_FLOAT_VEC3:   return 3;
            case GL_FLOAT_VEC4:   return 4;
            case GL_FLOAT_MAT2:   return 4;
            case GL_FLOAT_MAT3:   return 9;
            case GL_FLOAT_MAT4:   return 16;
            case GL_INT:          return 1;
            case GL_INT_VEC2:     return 2;
            case GL_INT_VEC3:     return 3;
            case GL_INT_VEC4:     return 4;
            case GL_UNSIGNED_INT: return 1;
        }
        assert(0 && "Unsupported type");
        return 0;
    }

    static void OpenGLGetAttribute(HProgram prog, uint32_t index, dmhash_t* name_hash, Type* type, uint32_t* element_count, uint32_t* num_values, int32_t* location)
    {
        assert(prog);
        OpenGLProgram* program_ptr = (OpenGLProgram*) prog;
        if (index >= program_ptr->m_Attributes.Size())
        {
            return;
        }

        OpenGLVertexAttribute& attr = program_ptr->m_Attributes[index];
        *name_hash                  = attr.m_NameHash;
        *type                       = GetGraphicsType(attr.m_Type);
        *num_values                 = attr.m_Count;
        *location                   = attr.m_Location;
        *element_count              = GetElementCount(attr.m_Type);
    }

    static void OpenGLSetViewport(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);

        glViewport(x, y, width, height);
        CHECK_GL_ERROR;
        context->m_ViewportRect[0] = x;
        context->m_ViewportRect[1] = y;
        context->m_ViewportRect[2] = width;
        context->m_ViewportRect[3] = height;
    }

    static void OpenGLSetConstantV4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        if (IsUnlinkedProgramEnabled(context))
        {
            return;
        }
        uint32_t block_member = UNIFORM_LOCATION_GET_OP2(base_location);

        if (block_member)
        {
            uint32_t block_index = UNIFORM_LOCATION_GET_OP0(base_location);
            uint32_t member_index = UNIFORM_LOCATION_GET_OP1(base_location);
            OpenGLScratchUniformBuffer& ubo = context->m_CurrentProgram->m_UniformBuffers[block_index];

            uint8_t* data_ptr = ubo.m_BlockMemory + ubo.m_Offsets[member_index];
            memcpy(data_ptr, data, sizeof(Vector4) * count);
            ubo.m_Dirty = true;
        }
        else
        {
            glUniform4fv(base_location, count, (const GLfloat*) data);
            CHECK_GL_ERROR;
        }
    }

    static void OpenGLSetConstantM4(HContext _context, const Vector4* data, int count, HUniformLocation base_location)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        if (IsUnlinkedProgramEnabled(context))
        {
            return;
        }
        uint32_t block_member = UNIFORM_LOCATION_GET_OP2(base_location);

        if (block_member)
        {
            uint32_t block_index = UNIFORM_LOCATION_GET_OP0(base_location);
            uint32_t member_index = UNIFORM_LOCATION_GET_OP1(base_location);
            OpenGLScratchUniformBuffer& ubo = context->m_CurrentProgram->m_UniformBuffers[block_index];

            uint8_t* data_ptr = ubo.m_BlockMemory + ubo.m_Offsets[member_index];
            memcpy(data_ptr, data, sizeof(Vector4) * count * 4);
            ubo.m_Dirty = true;
        }
        else
        {
            glUniformMatrix4fv(base_location, count, 0, (const GLfloat*) data);
            CHECK_GL_ERROR;
        }
    }

    static void OpenGLSetSampler(HContext _context, HUniformLocation location, int32_t unit)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);

        if (unit < 0 || unit >= DM_MAX_TEXTURE_UNITS)
        {
            dmLogError("Texture unit %d is out of range [0, %d).", unit, DM_MAX_TEXTURE_UNITS);
            return;
        }
        if (IsUnlinkedProgramEnabled(context))
        {
            return;
        }

        Type& texture_unit_type = context->m_CurrentProgram->m_TextureUnitTypes[unit];
        texture_unit_type = TYPE_BYTE;
        for (uint32_t i = 0; i < context->m_CurrentProgram->m_BaseProgram.m_Uniforms.Size(); ++i)
        {
            const Uniform& uniform = context->m_CurrentProgram->m_BaseProgram.m_Uniforms[i];
            if (uniform.m_Location == location)
            {
                texture_unit_type = uniform.m_Type;
                break;
            }
        }

        glUniform1i(location, unit);
        CHECK_GL_ERROR;
    }

#if __EMSCRIPTEN__
    static bool WebGLValidateFramebufferAttachmentDimensions(OpenGLContext* context, uint32_t buffer_type_flags, BufferType* color_buffer_flags, const RenderTargetCreationParams params)
    {
        uint32_t attachment_width      = -1;
        uint32_t attachment_height     = -1;
        uint32_t max_color_attachments = context->m_MultiTargetRenderingSupport ? MAX_BUFFER_COLOR_ATTACHMENTS : 1;

        for (int i = 0; i < max_color_attachments; ++i)
        {
            if (buffer_type_flags & color_buffer_flags[i])
            {
                const TextureCreationParams color_params = params.m_ColorBufferCreationParams[i];

                if (attachment_width == -1)
                {
                    attachment_width  = color_params.m_Width;
                    attachment_height = color_params.m_Height;
                }
                else if (attachment_width != color_params.m_Width || attachment_height != color_params.m_Height)
                {
                    return false;
                }
            }
        }

        if(buffer_type_flags & (BUFFER_TYPE_STENCIL_BIT | BUFFER_TYPE_DEPTH_BIT))
        {
            const TextureCreationParams depth_params = params.m_DepthBufferCreationParams;
            const TextureCreationParams stencil_params = params.m_StencilBufferCreationParams;

            if(!(buffer_type_flags & BUFFER_TYPE_STENCIL_BIT))
            {
                if (attachment_width != -1)
                {
                    return attachment_width  == depth_params.m_Width &&
                           attachment_height == depth_params.m_Height;
                }
            }
            else if(!(buffer_type_flags & BUFFER_TYPE_DEPTH_BIT))
            {
                if (attachment_width != -1)
                {
                    return attachment_width  == stencil_params.m_Width &&
                           attachment_height == stencil_params.m_Height;
                }
            }
            else
            {
                if (attachment_width == -1)
                {
                    return depth_params.m_Width == stencil_params.m_Width &&
                           depth_params.m_Height == stencil_params.m_Height;
                }

                return attachment_width  == depth_params.m_Width &&
                       attachment_height == depth_params.m_Height &&
                       attachment_width  == stencil_params.m_Width &&
                       attachment_height == stencil_params.m_Height;
            }
        }

        return true;
    }
#endif

    static void CreateRenderTargetAttachment(OpenGLContext* context, OpenGLRenderTargetAttachment& attachment, AttachmentType type, TextureParams& params, const TextureCreationParams creation_params, HTexture* texture)
    {
        attachment.m_Type = type;

        switch(type)
        {
            case ATTACHMENT_TYPE_BUFFER:
            {
                attachment.m_Buffer = AddNewGLHandle(context, 0);
                break;
            }
            case ATTACHMENT_TYPE_TEXTURE:
                assert(texture);
                *texture = NewTexture((HContext) context, creation_params);
                break;
            default: assert(0);
        }

        ClearTextureParamsData(params);
    }

    static inline void AttachRenderTargetAttachment(OpenGLContext* context, OpenGLRenderTargetAttachment& attachment, HTexture texture, GLenum* attachment_targets, uint32_t num_attachment_targets, CubeMapFace cube_map_face)
    {
        if (attachment.m_Attached && attachment.m_Type != ATTACHMENT_TYPE_TEXTURE)
        {
            return;
        }

        if (attachment.m_Type == ATTACHMENT_TYPE_BUFFER)
        {
            for (int i = 0; i < num_attachment_targets; ++i)
            {
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment_targets[i], GL_RENDERBUFFER, GetGLHandle(context, attachment.m_Buffer));
                CHECK_GL_ERROR;
            }
        }
        else if (attachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
        {
            OpenGLTexture* attachment_tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
            GLenum texture_target = attachment_tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + cube_map_face : GL_TEXTURE_2D;
            for (int i = 0; i < num_attachment_targets; ++i)
            {
                glFramebufferTexture2D(GL_FRAMEBUFFER, attachment_targets[i], texture_target, GetGLHandle(context, attachment_tex->m_TextureIds[0]), 0);
                CHECK_GL_ERROR;
            }
        }
        else assert(0);

        attachment.m_Attached = true;
    }

    static void ApplyRenderTargetAttachments(HContext _context, OpenGLRenderTarget* rt, bool update_current)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_ColorAttachments[i].m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                SetTexture(_context, rt->m_Base.m_TextureColor[i], rt->m_Base.m_ColorTextureParams[i]);

                GLenum attachments[] = { (GLenum) GL_COLOR_ATTACHMENT0 + i };
                AttachRenderTargetAttachment(context, rt->m_ColorAttachments[i], rt->m_Base.m_TextureColor[i], attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
            }
        }

        if (rt->m_DepthStencilAttachment.m_Type != ATTACHMENT_TYPE_UNUSED)
        {
            if (rt->m_DepthStencilAttachment.m_Type == ATTACHMENT_TYPE_BUFFER)
            {
                glBindRenderbuffer(GL_RENDERBUFFER, EnsureGLRenderbuffer(context, rt->m_DepthStencilAttachment.m_Buffer));
                glRenderbufferStorage(GL_RENDERBUFFER, DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH_STENCIL, rt->m_Base.m_DepthStencilTextureParams.m_Width, rt->m_Base.m_DepthStencilTextureParams.m_Height);
                CHECK_GL_ERROR;
    #ifdef GL_DEPTH_STENCIL_ATTACHMENT
                // if we have the capability of GL_DEPTH_STENCIL_ATTACHMENT, create a single combined depth-stencil buffer
                GLenum attachments[] = { GL_DEPTH_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
    #else
                // create a depth-stencil that has the same buffer attached to both GL_DEPTH_ATTACHMENT and GL_STENCIL_ATTACHMENT (typical ES <= 2.0)
                GLenum attachments[] = { GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
    #endif
                glBindRenderbuffer(GL_RENDERBUFFER, 0);
            }
            else if (rt->m_DepthStencilAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                OpenGLTexture* attachment_tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, rt->m_Base.m_TextureDepthStencil);

                // Context restore: this branch bypasses SetTexture (see the workaround note below), so the
                // regenerate-and-reapply-sampler-state guard from OpenGLSetTexture is mirrored here.
                if (GetGLHandle(context, attachment_tex->m_TextureIds[0]) == 0)
                {
                    EnsureGLTexture(context, attachment_tex->m_TextureIds[0]);
                    ApplySamplerState(context, attachment_tex);
                }

                // JG: This is a workaround! We can't use SetTexture here since there is no compound format for depth+stencil, and I don't want to introduce one *right now* just for OpenGL..

                GLenum texture_target = attachment_tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP : GL_TEXTURE_2D;
                glBindTexture(texture_target, GetGLHandle(context, attachment_tex->m_TextureIds[0]));
                CHECK_GL_ERROR;

                 // The data type (DMGRAPHICS_TYPE_UNSIGNED_INT_24_8) might change later when we introduce 32f depth formats
                uint32_t face_count = attachment_tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
                for (uint32_t face = 0; face < face_count; ++face)
                {
                    GLenum image_target = attachment_tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + face : GL_TEXTURE_2D;
                    glTexImage2D(image_target, 0,
                        DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH24_STENCIL8,
                        rt->m_Base.m_DepthStencilTextureParams.m_Width,
                        rt->m_Base.m_DepthStencilTextureParams.m_Height,
                        0, DMGRAPHICS_FORMAT_DEPTH_STENCIL, DMGRAPHICS_TYPE_UNSIGNED_INT_24_8, 0);
                    CHECK_GL_ERROR;
                }

                attachment_tex->m_Base.m_Width       = rt->m_Base.m_DepthStencilTextureParams.m_Width;
                attachment_tex->m_Base.m_Height      = rt->m_Base.m_DepthStencilTextureParams.m_Height;
                attachment_tex->m_Base.m_Format      = TEXTURE_FORMAT_DEPTH;
                attachment_tex->m_Base.m_MipMapCount = 1;
                attachment_tex->m_AllocatedMipMapMask = 1;
                attachment_tex->m_AllocatedLevelSizes[0].m_Width  = rt->m_Base.m_DepthStencilTextureParams.m_Width;
                attachment_tex->m_AllocatedLevelSizes[0].m_Height = rt->m_Base.m_DepthStencilTextureParams.m_Height;
                attachment_tex->m_AllocatedLevelSizes[0].m_Extent = 0;
                glBindTexture(texture_target, 0);
            #ifdef GL_DEPTH_STENCIL_ATTACHMENT
                GLenum attachments[] = { GL_DEPTH_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
            #else
                GLenum attachments[] = { GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
            #endif
            }
            else
            {
                assert(0);
            }
        }
        else
        {
            if (rt->m_DepthAttachment.m_Type == ATTACHMENT_TYPE_BUFFER)
            {
                glBindRenderbuffer(GL_RENDERBUFFER, EnsureGLRenderbuffer(context, rt->m_DepthAttachment.m_Buffer));
                glRenderbufferStorage(GL_RENDERBUFFER, GetDepthBufferFormat(context), rt->m_Base.m_DepthBufferParams.m_Width, rt->m_Base.m_DepthBufferParams.m_Height);
                CHECK_GL_ERROR;

                GLenum attachments[] = { GL_DEPTH_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthAttachment, rt->m_Base.m_TextureDepth, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);

                glBindRenderbuffer(GL_RENDERBUFFER, 0);
            }
            else if (rt->m_DepthAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                SetTexture(_context, rt->m_Base.m_TextureDepth, rt->m_Base.m_DepthBufferParams);

                GLenum attachments[] = { GL_DEPTH_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_DepthAttachment, rt->m_Base.m_TextureDepth, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
            }

            if (rt->m_StencilAttachment.m_Type == ATTACHMENT_TYPE_BUFFER)
            {
                glBindRenderbuffer(GL_RENDERBUFFER, EnsureGLRenderbuffer(context, rt->m_StencilAttachment.m_Buffer));
                glRenderbufferStorage(GL_RENDERBUFFER, DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL8, rt->m_Base.m_StencilBufferParams.m_Width, rt->m_Base.m_StencilBufferParams.m_Height);
                CHECK_GL_ERROR;

                GLenum attachments[] = { GL_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_StencilAttachment, rt->m_Base.m_TextureStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);

                glBindRenderbuffer(GL_RENDERBUFFER, 0);
            }
            else if (rt->m_StencilAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                SetTexture(_context, rt->m_Base.m_TextureStencil, rt->m_Base.m_StencilBufferParams);

                GLenum attachments[] = { GL_STENCIL_ATTACHMENT };
                AttachRenderTargetAttachment(context, rt->m_StencilAttachment, rt->m_Base.m_TextureStencil, attachments, DM_ARRAY_SIZE(attachments), rt->m_Base.m_CubeMapFace);
            }
        }
    }

    static void AttachCubeMapRenderTargetFace(OpenGLContext* context, OpenGLRenderTarget* rt, CubeMapFace face)
    {
        assert(rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP);
        rt->m_Base.m_CubeMapFace = face;

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_ColorAttachments[i].m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                GLenum attachment = GL_COLOR_ATTACHMENT0 + i;
                AttachRenderTargetAttachment(context, rt->m_ColorAttachments[i], rt->m_Base.m_TextureColor[i], &attachment, 1, face);
            }
        }

        if (rt->m_DepthStencilAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
        {
#ifdef GL_DEPTH_STENCIL_ATTACHMENT
            GLenum attachments[] = { GL_DEPTH_STENCIL_ATTACHMENT };
#else
            GLenum attachments[] = { GL_DEPTH_ATTACHMENT, GL_STENCIL_ATTACHMENT };
#endif
            AttachRenderTargetAttachment(context, rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil, attachments, DM_ARRAY_SIZE(attachments), face);
        }
        else
        {
            if (rt->m_DepthAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                GLenum attachment = GL_DEPTH_ATTACHMENT;
                AttachRenderTargetAttachment(context, rt->m_DepthAttachment, rt->m_Base.m_TextureDepth, &attachment, 1, face);
            }
            if (rt->m_StencilAttachment.m_Type == ATTACHMENT_TYPE_TEXTURE)
            {
                GLenum attachment = GL_STENCIL_ATTACHMENT;
                AttachRenderTargetAttachment(context, rt->m_StencilAttachment, rt->m_Base.m_TextureStencil, &attachment, 1, face);
            }
        }
    }

    static uint32_t OpenGLGetSupportedSampleCounts(OpenGLContext* context)
    {
        if (!context->m_IsGles3Version || !PFN_glRenderbufferStorageMultisample || !PFN_glBlitFramebuffer || !PFN_glReadBuffer || !PFN_glDrawBuffers)
        {
            return 1;
        }

        GLint max_samples = OpenGLGetInteger(GL_MAX_SAMPLES);
        uint32_t supported_sample_counts = 1;
        for (uint32_t sample_count = 2; sample_count <= (uint32_t) dmMath::Max(1, max_samples); sample_count <<= 1)
        {
            supported_sample_counts |= sample_count;
        }
        return supported_sample_counts;
    }

    static void SetMultisampleRenderbufferStorage(OpenGLContext* context, HOpenglID buffer, uint32_t sample_count, GLenum format, uint32_t width, uint32_t height)
    {
        glBindRenderbuffer(GL_RENDERBUFFER, GetGLHandle(context, buffer));
        PFN_glRenderbufferStorageMultisample(GL_RENDERBUFFER, sample_count, format, width, height);
    }

    static void CreateMultisampleRenderbuffer(OpenGLContext* context, HOpenglID buffer, uint32_t sample_count, GLenum format, uint32_t width, uint32_t height, GLenum attachment)
    {
        GLuint handle = EnsureGLRenderbuffer(context, buffer);
        SetMultisampleRenderbufferStorage(context, buffer, sample_count, format, width, height);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, attachment, GL_RENDERBUFFER, handle);
        CHECK_GL_ERROR;
    }

    static GLenum GetOpenGLRenderbufferFormat(OpenGLContext* context, TextureFormat texture_format)
    {
        switch (texture_format)
        {
            case TEXTURE_FORMAT_LUMINANCE:       return GL_R8;
            case TEXTURE_FORMAT_LUMINANCE_ALPHA: return GL_RG8;
            case TEXTURE_FORMAT_RGB:             return GL_RGB8;
            case TEXTURE_FORMAT_RGBA:            return GL_RGBA8;
            case TEXTURE_FORMAT_RGB_16BPP:       return GL_RGB565;
            case TEXTURE_FORMAT_RGBA_16BPP:      return GL_RGBA4;
            case TEXTURE_FORMAT_BGRA8U:          return GL_RGBA8;
            default:
            {
                GLint internal_format = 0;
                GLenum format = 0;
                GLenum type = 0;
                GetOpenGLSetTextureParams(context, texture_format, internal_format, format, type);
                return internal_format;
            }
        }
    }

    static void CreateMultisampleRenderTargetAttachments(OpenGLContext* context, OpenGLRenderTarget* rt)
    {
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_BufferTypeFlags & (BUFFER_TYPE_COLOR0_BIT << i))
            {
                GLenum renderbuffer_format = GetOpenGLRenderbufferFormat(context, rt->m_Base.m_ColorTextureParams[i].m_Format);
                CreateMultisampleRenderbuffer(context, rt->m_MultisampleColorBuffers[i], rt->m_Base.m_SampleCount, renderbuffer_format,
                    rt->m_Base.m_ColorTextureParams[i].m_Width, rt->m_Base.m_ColorTextureParams[i].m_Height, GL_COLOR_ATTACHMENT0 + i);
            }
        }

        const bool has_depth = (rt->m_BufferTypeFlags & BUFFER_TYPE_DEPTH_BIT) != 0;
        const bool has_stencil = (rt->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT) != 0;
        if (has_depth && has_stencil && context->m_PackedDepthStencilSupport)
        {
            CreateMultisampleRenderbuffer(context, rt->m_MultisampleDepthStencilBuffer, rt->m_Base.m_SampleCount, DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH_STENCIL,
                rt->m_Base.m_DepthStencilTextureParams.m_Width, rt->m_Base.m_DepthStencilTextureParams.m_Height, GL_DEPTH_ATTACHMENT);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, GetGLHandle(context, rt->m_MultisampleDepthStencilBuffer));
            CHECK_GL_ERROR;
        }
        else
        {
            if (has_depth)
            {
                CreateMultisampleRenderbuffer(context, rt->m_MultisampleDepthBuffer, rt->m_Base.m_SampleCount, GetDepthBufferFormat(context),
                    rt->m_Base.m_DepthBufferParams.m_Width, rt->m_Base.m_DepthBufferParams.m_Height, GL_DEPTH_ATTACHMENT);
            }
            if (has_stencil)
            {
                CreateMultisampleRenderbuffer(context, rt->m_MultisampleStencilBuffer, rt->m_Base.m_SampleCount, DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL8,
                    rt->m_Base.m_StencilBufferParams.m_Width, rt->m_Base.m_StencilBufferParams.m_Height, GL_STENCIL_ATTACHMENT);
            }
        }
        glBindRenderbuffer(GL_RENDERBUFFER, 0);
    }

    static void RestoreRenderTargetFramebuffer(OpenGLContext* context)
    {
        OpenGLRenderTarget* rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
        glBindFramebuffer(GL_FRAMEBUFFER, rt ? GetGLHandle(context, rt->m_Id) : dmPlatform::OpenGLGetDefaultFramebufferId());
    }

    // Draw and read buffer selection is framebuffer state. Set it before checking
    // completeness, including when COLOR0 is absent or there are gaps between outputs.
    static void SetFramebufferColorBuffers(const OpenGLRenderTarget* rt)
    {
        GLenum buffers[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        GLenum first = GL_NONE;
        uint32_t count = 0;
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_Base.m_TextureColor[i])
            {
                const GLenum attachment = GL_COLOR_ATTACHMENT0 + i;
                buffers[i] = attachment;
                if (!count)
                {
                    first = attachment;
                }
                count = i + 1;
            }
        }
        if (count > 1)
        {
#if defined(__EMSCRIPTEN__)
            glDrawBuffers(count, buffers);
#else
            if (PFN_glDrawBuffers)
            {
                PFN_glDrawBuffers(count, buffers);
            }
#endif
            if (first != GL_COLOR_ATTACHMENT0 && PFN_glReadBuffer)
            {
                PFN_glReadBuffer(first);
            }
        }
#if !defined(GL_ES_VERSION_2_0)
        else if (!count)
        {
            glDrawBuffer(GL_NONE);
            glReadBuffer(GL_NONE);
        }
#endif
        CHECK_GL_ERROR;
    }

    // Creates the framebuffers of a render target and the storage of its attachments, into handle
    // slots allocated by OpenGLNewRenderTarget. The same code restores the render target after a
    // lost context, from the params kept on it, so every engine-visible handle stays stable.
    static void CreateRenderTargetGLObjects(OpenGLContext* context, OpenGLRenderTarget* rt)
    {
        const bool multisample = rt->m_Base.m_SampleCount > 1;
        glBindFramebuffer(GL_FRAMEBUFFER, EnsureGLFramebuffer(context, multisample ? rt->m_ResolveId : rt->m_Id));
        CHECK_GL_ERROR;

        // Nothing is attached to a new framebuffer
        for (int i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            rt->m_ColorAttachments[i].m_Attached = false;
        }

        rt->m_DepthAttachment.m_Attached        = false;
        rt->m_StencilAttachment.m_Attached      = false;
        rt->m_DepthStencilAttachment.m_Attached = false;

        ApplyRenderTargetAttachments((HContext) context, rt, false);

        SetFramebufferColorBuffers(rt);
        CHECK_GL_FRAMEBUFFER_ERROR;

        if (multisample)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, EnsureGLFramebuffer(context, rt->m_Id));
            CreateMultisampleRenderTargetAttachments(context, rt);
            SetFramebufferColorBuffers(rt);
            CHECK_GL_FRAMEBUFFER_ERROR;
        }

        RestoreRenderTargetFramebuffer(context);
        CHECK_GL_ERROR;
    }

    static HRenderTarget OpenGLNewRenderTarget(HContext _context, uint32_t buffer_type_flags, const RenderTargetCreationParams params)
    {
        OpenGLContext* context        = (OpenGLContext*) _context;
        bool use_depth_attachment     = buffer_type_flags & dmGraphics::BUFFER_TYPE_DEPTH_BIT;
        bool use_stencil_attachment   = buffer_type_flags & dmGraphics::BUFFER_TYPE_STENCIL_BIT;
        bool depth_texture            = params.m_DepthTexture;
        bool stencil_texture          = params.m_StencilTexture;

        BufferType color_buffer_flags[] = {
            BUFFER_TYPE_COLOR0_BIT,
            BUFFER_TYPE_COLOR1_BIT,
            BUFFER_TYPE_COLOR2_BIT,
            BUFFER_TYPE_COLOR3_BIT,
        };

        // Packed depth/stencil storage supports depth sampling, but not stencil sampling.
        if (use_stencil_attachment && params.m_StencilTexture)
        {
            dmLogWarning("Stencil texture sampling is not supported on the OpenGL adapter.");
        }

        if (use_depth_attachment && use_stencil_attachment && stencil_texture != depth_texture)
        {
            // Sampling depth without sampling stencil still uses a packed depth/stencil texture.
            // Only warn when stencil sampling was requested with a depth render buffer.
            if (stencil_texture)
            {
                dmLogWarning("Creating a RenderTarget with different backing storage (depth: %s != stencil: %s), defaulting to the depth buffer type for both.",
                    (depth_texture ? "texture" : "buffer"),
                    (stencil_texture ? "texture" : "buffer"));
            }
            stencil_texture = depth_texture;
        }

        // Emscripten: WebGL 1 requires the "WEBGL_draw_buffers" extension to load the PFN_glDrawBuffers pointer,
        //             but for WebGL 2 we have support natively and no way of loading the pointer via glfwGetprocAddress
    #if __EMSCRIPTEN__
        if (!WebGLValidateFramebufferAttachmentDimensions(context, buffer_type_flags, color_buffer_flags, params))
        {
            dmLogError("All attachments must have the same size when running on WebGL!");
            return 0;
        }
    #endif

        OpenGLRenderTarget* rt = new OpenGLRenderTarget();
        rt->m_BufferTypeFlags  = buffer_type_flags;
        rt->m_Base.m_Id        = GetNextRenderTargetId();
        memcpy(rt->m_Base.m_ColorTextureParams, params.m_ColorBufferParams, sizeof(TextureParams) * MAX_BUFFER_COLOR_ATTACHMENTS);
        rt->m_Base.m_DepthBufferParams         = params.m_DepthBufferParams;
        rt->m_Base.m_StencilBufferParams       = params.m_StencilBufferParams;
        rt->m_Base.m_DepthStencilTextureParams = use_depth_attachment ? params.m_DepthBufferParams : params.m_StencilBufferParams;
        // Cubemap MSAA needs separate multisample storage for each face in order
        // to preserve attachment contents when a face is loaded again. Until the
        // adapter owns those per-face surfaces, use the public fallback behavior.
        uint32_t supported_sample_counts = params.m_TextureType == TEXTURE_TYPE_CUBE_MAP ? 1 : OpenGLGetSupportedSampleCounts(context);
        rt->m_Base.m_SampleCount = ConformRenderTargetSampleCount(params.m_SampleCount, supported_sample_counts, "OpenGL");
        rt->m_Base.m_TextureType = params.m_TextureType;

        rt->m_Id = AddNewGLHandle(context, 0);
        if (rt->m_Base.m_SampleCount > 1)
        {
            // Every multisample renderbuffer gets a slot, a GL object only the ones in use
            rt->m_ResolveId = AddNewGLHandle(context, 0);
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                rt->m_MultisampleColorBuffers[i] = AddNewGLHandle(context, 0);
            }

            rt->m_MultisampleDepthBuffer        = AddNewGLHandle(context, 0);
            rt->m_MultisampleStencilBuffer      = AddNewGLHandle(context, 0);
            rt->m_MultisampleDepthStencilBuffer = AddNewGLHandle(context, 0);
        }

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (buffer_type_flags & color_buffer_flags[i])
            {
                uint32_t color_buffer_index = GetBufferTypeIndex(color_buffer_flags[i]);
                // GL stores the multisample data in renderbuffers. The texture is always persistent.
                TextureCreationParams creation = GetResolveTextureCreationParams(params.m_ColorBufferCreationParams[color_buffer_index]);
                CreateRenderTargetAttachment(context, rt->m_ColorAttachments[i], ATTACHMENT_TYPE_TEXTURE, rt->m_Base.m_ColorTextureParams[color_buffer_index], creation, &rt->m_Base.m_TextureColor[color_buffer_index]);
                ++rt->m_Base.m_ColorAttachmentCount;
            }
        }

        if (use_depth_attachment || use_stencil_attachment)
        {
            if (use_depth_attachment && use_stencil_attachment)
            {
                // If both depth and stencil attachments are requested, we create a shared texture for both attachments since we cannot mix and match buffers and textures as attachments in OpenGL.
                if (depth_texture)
                {
                    CreateRenderTargetAttachment(context, rt->m_DepthStencilAttachment, ATTACHMENT_TYPE_TEXTURE, rt->m_Base.m_DepthStencilTextureParams, params.m_DepthBufferCreationParams, &rt->m_Base.m_TextureDepthStencil);
                }
                else if (context->m_PackedDepthStencilSupport)
                {
                    CreateRenderTargetAttachment(context, rt->m_DepthStencilAttachment, ATTACHMENT_TYPE_BUFFER, rt->m_Base.m_DepthStencilTextureParams, params.m_DepthBufferCreationParams, 0);
                }
                else
                {
                    CreateRenderTargetAttachment(context, rt->m_DepthAttachment, ATTACHMENT_TYPE_BUFFER, rt->m_Base.m_DepthBufferParams, params.m_DepthBufferCreationParams, 0);
                    CreateRenderTargetAttachment(context, rt->m_StencilAttachment, ATTACHMENT_TYPE_BUFFER, rt->m_Base.m_StencilBufferParams, params.m_StencilBufferCreationParams, 0);
                }
            }
            else if (use_depth_attachment)
            {
                CreateRenderTargetAttachment(context, rt->m_DepthAttachment, depth_texture ? ATTACHMENT_TYPE_TEXTURE : ATTACHMENT_TYPE_BUFFER, rt->m_Base.m_DepthBufferParams, params.m_DepthBufferCreationParams, depth_texture ? &rt->m_Base.m_TextureDepth : 0);
            }
            else if (use_stencil_attachment)
            {
                CreateRenderTargetAttachment(context, rt->m_StencilAttachment, ATTACHMENT_TYPE_BUFFER, rt->m_Base.m_StencilBufferParams, params.m_StencilBufferCreationParams, 0);
            }
        }

        CreateRenderTargetGLObjects(context, rt);

        // Serialize slot reuse and container growth with the texture worker.
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, rt, ASSET_TYPE_RENDER_TARGET);
    }

    static void DeleteRenderTargetAttachment(OpenGLRenderTargetAttachment& attachment, HTexture& texture)
    {
        if (attachment.m_Type == ATTACHMENT_TYPE_BUFFER && attachment.m_Buffer)
        {
            GLuint handle = GetGLHandle(g_Context, attachment.m_Buffer);
            glDeleteRenderbuffers(1, &handle);
            CleanupGLHandle(g_Context, attachment.m_Buffer);
            attachment.m_Buffer = 0;
        }
        else if (attachment.m_Type == ATTACHMENT_TYPE_TEXTURE && texture)
        {
            DeleteTexture((HContext)g_Context, texture);
            texture = 0;
        }
    }

    static void OpenGLDeleteRenderTarget(HContext _context, HRenderTarget render_target)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLRenderTarget* rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);

        if (context->m_CurrentRenderTarget == render_target)
        {
            OpenGLSetRenderTarget(_context, 0, RenderTargetBindingParams());
        }

        GLuint handle = GetGLHandle(context, rt->m_Id);
        glDeleteFramebuffers(1, &handle);
        CleanupGLHandle(context, rt->m_Id);

        if (rt->m_Base.m_SampleCount > 1)
        {
            handle = GetGLHandle(context, rt->m_ResolveId);
            glDeleteFramebuffers(1, &handle);
            CleanupGLHandle(context, rt->m_ResolveId);

            // Every multisample renderbuffer has a slot, the unused ones hold no GL object
            HOpenglID renderbuffers[MAX_BUFFER_COLOR_ATTACHMENTS + 3];
            memcpy(renderbuffers, rt->m_MultisampleColorBuffers, sizeof(rt->m_MultisampleColorBuffers));
            renderbuffers[MAX_BUFFER_COLOR_ATTACHMENTS]     = rt->m_MultisampleDepthBuffer;
            renderbuffers[MAX_BUFFER_COLOR_ATTACHMENTS + 1] = rt->m_MultisampleStencilBuffer;
            renderbuffers[MAX_BUFFER_COLOR_ATTACHMENTS + 2] = rt->m_MultisampleDepthStencilBuffer;
            for (uint32_t i = 0; i < DM_ARRAY_SIZE(renderbuffers); ++i)
            {
                handle = GetGLHandle(context, renderbuffers[i]);
                glDeleteRenderbuffers(1, &handle);
                CleanupGLHandle(context, renderbuffers[i]);
            }
        }

        for (uint8_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; i++)
        {
            DeleteRenderTargetAttachment(rt->m_ColorAttachments[i], rt->m_Base.m_TextureColor[i]);
        }

        DeleteRenderTargetAttachment(rt->m_DepthStencilAttachment, rt->m_Base.m_TextureDepthStencil);
        DeleteRenderTargetAttachment(rt->m_DepthAttachment, rt->m_Base.m_TextureDepth);
        DeleteRenderTargetAttachment(rt->m_StencilAttachment, rt->m_Base.m_TextureStencil);

        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            context->m_BaseContext.m_AssetHandleContainer.Release(render_target);
        }

        delete rt;
    }

    // Context-loss recovery for render targets. Unlike textures/buffers/programs they are not
    // resource-backed in general (render scripts create them at runtime) and their contents are
    // transient (re-rendered every frame), so they are recreated wholesale here instead of through
    // the resource reload worklist.
    static void OpenGLRestoreRenderTargets(OpenGLContext* context)
    {
        dmArray<HRenderTarget>& render_targets = context->m_BaseContext.m_RenderTargets;
        for (uint32_t i = 0; i < render_targets.Size(); ++i)
        {
            OpenGLRenderTarget* rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_targets[i]);
            if (rt == 0x0 || GetGLHandle(context, rt->m_Id) != 0)
            {
                continue; // reload without a preceding context loss
            }

            CreateRenderTargetGLObjects(context, rt);
        }
    }

    uint32_t OpenGLGetDefaultFramebufferId(HContext _context)
    {
        return dmPlatform::OpenGLGetDefaultFramebufferId();
    }

    static void SetResolveScissorEnabled(bool enabled)
    {
        // Blits only use scissor zero. Global enable/disable would overwrite every viewport.
        if (PFN_glEnablei && PFN_glDisablei)
        {
            (enabled ? PFN_glEnablei : PFN_glDisablei)(GL_SCISSOR_TEST, 0);
        }
        else if (enabled)
        {
            glEnable(GL_SCISSOR_TEST);
        }
        else
        {
            glDisable(GL_SCISSOR_TEST);
        }
    }

    static void ResolveMultisampleRenderTarget(OpenGLContext* context, OpenGLRenderTarget* rt)
    {
        if (!rt || rt->m_Base.m_SampleCount <= 1)
        {
            return;
        }

        // Blits obey the native scissor test, which extensions can change outside the pipeline cache.
        const bool scissor_enabled = glIsEnabled(GL_SCISSOR_TEST);
        if (scissor_enabled)
        {
            SetResolveScissorEnabled(false);
        }

        glBindFramebuffer(GL_READ_FRAMEBUFFER, GetGLHandle(context, rt->m_Id));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GetGLHandle(context, rt->m_ResolveId));
        GLenum draw_buffers[MAX_BUFFER_COLOR_ATTACHMENTS] = {};
        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            if (rt->m_BufferTypeFlags & (BUFFER_TYPE_COLOR0_BIT << i))
            {
                GLenum attachment = GL_COLOR_ATTACHMENT0 + i;
                PFN_glReadBuffer(attachment);
                // GLES requires COLOR_ATTACHMENTi in slot i. Enable just that slot for this blit.
                draw_buffers[i] = attachment;
                PFN_glDrawBuffers(i + 1, draw_buffers);
                draw_buffers[i] = GL_NONE;
                const TextureParams& params = rt->m_Base.m_ColorTextureParams[i];
                PFN_glBlitFramebuffer(0, 0, params.m_Width, params.m_Height, 0, 0, params.m_Width, params.m_Height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
                CHECK_GL_ERROR;
            }
        }

        glBindFramebuffer(GL_FRAMEBUFFER, GetGLHandle(context, rt->m_Id));
        if (scissor_enabled)
        {
            SetResolveScissorEnabled(true);
        }
    }

    static void OpenGLSetRenderTarget(HContext _context, HRenderTarget render_target, const RenderTargetBindingParams& params)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLRenderTarget* rt = 0;

        if (context->m_CurrentRenderTarget)
        {
            OpenGLRenderTarget* current_rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, context->m_CurrentRenderTarget);
            ResolveMultisampleRenderTarget(context, current_rt);
        }

        if (render_target != 0)
        {
            rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        }

        if(PFN_glInvalidateFramebuffer != NULL)
        {
            if(context->m_FrameBufferInvalidateBits)
            {
                uint32_t invalidate_bits = context->m_FrameBufferInvalidateBits;
                if((invalidate_bits & (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT)) && (context->m_PackedDepthStencilSupport))
                {
                    // if packed depth/stencil buffer is used and either is set as transient, force both non-transient (as both will otherwise be transient).
                    invalidate_bits &= ~(BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT);
                }
                GLenum types[MAX_BUFFER_TYPE_COUNT];
                uint32_t types_count = 0;
                if(invalidate_bits & BUFFER_TYPE_COLOR0_BIT)
                {
                    types[types_count++] = context->m_FrameBufferInvalidateAttachments ? DMGRAPHICS_RENDER_BUFFER_COLOR_ATTACHMENT : DMGRAPHICS_RENDER_BUFFER_COLOR;
                }
                if(invalidate_bits & BUFFER_TYPE_DEPTH_BIT)
                {
                    types[types_count++] = context->m_FrameBufferInvalidateAttachments ? DMGRAPHICS_RENDER_BUFFER_DEPTH_ATTACHMENT : DMGRAPHICS_RENDER_BUFFER_DEPTH;
                }
                if(invalidate_bits & BUFFER_TYPE_STENCIL_BIT)
                {
                    types[types_count++] = context->m_FrameBufferInvalidateAttachments ? DMGRAPHICS_RENDER_BUFFER_STENCIL_ATTACHMENT : DMGRAPHICS_RENDER_BUFFER_STENCIL;
                }
                PFN_glInvalidateFramebuffer( GL_FRAMEBUFFER, types_count, &types[0] );
            }
            context->m_FrameBufferInvalidateBits = params.m_TransientBufferTypes;
#if defined(DM_PLATFORM_IOS)
            context->m_FrameBufferInvalidateAttachments = 1; // always attachments on iOS
#else
            context->m_FrameBufferInvalidateAttachments = rt != NULL;
#endif
        }
        if (rt && rt->m_Base.m_TextureType == TEXTURE_TYPE_CUBE_MAP)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, GetGLHandle(context, rt->m_Base.m_SampleCount > 1 ? rt->m_ResolveId : rt->m_Id));
            AttachCubeMapRenderTargetFace(context, rt, params.m_CubeMapFace);
            CHECK_GL_FRAMEBUFFER_ERROR;
        }
        glBindFramebuffer(GL_FRAMEBUFFER, rt == NULL ? dmPlatform::OpenGLGetDefaultFramebufferId() : GetGLHandle(context, rt->m_Id));
        CHECK_GL_ERROR;
        context->m_CurrentRenderTarget = render_target;
        context->m_BaseContext.m_BoundRenderTarget = rt ? render_target : DM_RENDER_TARGET_BACKBUFFER;

        // Framebuffer status queries can stall WebGL. Creation and attachment changes
        // are checked separately; only verify ordinary binds when requested.
        if (context->m_BaseContext.m_VerifyGraphicsCalls)
        {
            CHECK_GL_FRAMEBUFFER_ERROR;
        }
    }

    static void OpenGLSetRenderTargetSize(HContext _context, HRenderTarget render_target, uint32_t width, uint32_t height)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLRenderTarget* rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);

        for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
        {
            rt->m_Base.m_ColorTextureParams[i].m_Width  = width;
            rt->m_Base.m_ColorTextureParams[i].m_Height = height;
        }

        rt->m_Base.m_DepthStencilTextureParams.m_Width  = width;
        rt->m_Base.m_DepthStencilTextureParams.m_Height = height;
        rt->m_Base.m_DepthBufferParams.m_Width          = width;
        rt->m_Base.m_DepthBufferParams.m_Height         = height;
        rt->m_Base.m_StencilBufferParams.m_Width        = width;
        rt->m_Base.m_StencilBufferParams.m_Height       = height;

        // A render target lost with the context is restored with the size set here
        if (GetGLHandle(context, rt->m_Id) == 0)
        {
            return;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, GetGLHandle(context, rt->m_Base.m_SampleCount > 1 ? rt->m_ResolveId : rt->m_Id));
        ApplyRenderTargetAttachments(_context, rt, true);
        CHECK_GL_FRAMEBUFFER_ERROR;

        if (rt->m_Base.m_SampleCount > 1)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, GetGLHandle(context, rt->m_Id));
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (rt->m_BufferTypeFlags & (BUFFER_TYPE_COLOR0_BIT << i))
                {
                    GLenum renderbuffer_format = GetOpenGLRenderbufferFormat(context, rt->m_Base.m_ColorTextureParams[i].m_Format);
                    SetMultisampleRenderbufferStorage(context, rt->m_MultisampleColorBuffers[i], rt->m_Base.m_SampleCount, renderbuffer_format, width, height);
                }
            }
            if ((rt->m_BufferTypeFlags & (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT)) == (BUFFER_TYPE_DEPTH_BIT | BUFFER_TYPE_STENCIL_BIT) && context->m_PackedDepthStencilSupport)
            {
                SetMultisampleRenderbufferStorage(context, rt->m_MultisampleDepthStencilBuffer, rt->m_Base.m_SampleCount, DMGRAPHICS_RENDER_BUFFER_FORMAT_DEPTH_STENCIL, width, height);
            }
            else
            {
                if (rt->m_BufferTypeFlags & BUFFER_TYPE_DEPTH_BIT)
                {
                    SetMultisampleRenderbufferStorage(context, rt->m_MultisampleDepthBuffer, rt->m_Base.m_SampleCount, GetDepthBufferFormat(context), width, height);
                }
                if (rt->m_BufferTypeFlags & BUFFER_TYPE_STENCIL_BIT)
                {
                    SetMultisampleRenderbufferStorage(context, rt->m_MultisampleStencilBuffer, rt->m_Base.m_SampleCount, DMGRAPHICS_RENDER_BUFFER_FORMAT_STENCIL8, width, height);
                }
            }
            glBindRenderbuffer(GL_RENDERBUFFER, 0);
            CHECK_GL_FRAMEBUFFER_ERROR;
        }

        RestoreRenderTargetFramebuffer(context);
    }

    static uint32_t OpenGLGetMaxTextureSize(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        return context->m_MaxTextureSize;
    }

    static inline void SetSampler(OpenGLContext* context, OpenGLSampler* sampler, TextureFilter min_filter, TextureFilter mag_Filter, TextureWrap wrap_u, TextureWrap wrap_v, TextureWrap wrap_w, float max_anisotropy)
    {
        sampler->m_MinFilter = min_filter;
        sampler->m_MagFilter = mag_Filter;
        sampler->m_AddressModeU = wrap_u;
        sampler->m_AddressModeV = wrap_v;
        sampler->m_AddressModeW = wrap_w;
        sampler->m_MaxAnisotropy = dmMath::Min(max_anisotropy, context->m_MaxAnisotropy);
    }

    static void ApplySamplerState(OpenGLContext* context, const OpenGLTexture* texture)
    {
        if (!texture || texture->m_Base.m_NumTextureIds == 0)
        {
            return;
        }

        // Pure compute/storage textures that are never sampled don't need sampler state
        if ((texture->m_Base.m_Type == TEXTURE_TYPE_IMAGE_2D || texture->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D) &&
            !(texture->m_Base.m_UsageHintFlags & TEXTURE_USAGE_FLAG_SAMPLE))
        {
            return;
        }

        GLenum gl_type = GetOpenGLTextureType(texture->m_Base.m_Type);

        for (uint16_t idx = 0; idx < texture->m_Base.m_NumTextureIds; ++idx)
        {
            GLuint gl_id = GetGLHandle(context, texture->m_TextureIds[idx]);

            glBindTexture(gl_type, gl_id);
            CHECK_GL_ERROR;

            TextureFilter min_filter = texture->m_Sampler.m_MinFilter;
            TextureFilter mag_filter = texture->m_Sampler.m_MagFilter;

            if (min_filter == TEXTURE_FILTER_DEFAULT)
            {
                min_filter = context->m_BaseContext.m_DefaultTextureMinFilter;
            }
            if (mag_filter == TEXTURE_FILTER_DEFAULT)
            {
                mag_filter = context->m_BaseContext.m_DefaultTextureMagFilter;
            }

            GLenum gl_min_filter = GetOpenGLTextureFilter(min_filter);
            GLenum gl_mag_filter = GetOpenGLTextureFilter(mag_filter);

            // Using a mipmapped min filter without any mipmaps will break the sampler
            if (texture->m_Base.m_MipMapCount <= 1)
            {
                gl_min_filter = GetNonMipMapVersionOfFilter(gl_min_filter);
            }

            glTexParameteri(gl_type, GL_TEXTURE_MIN_FILTER, gl_min_filter);
            CHECK_GL_ERROR;

            glTexParameteri(gl_type, GL_TEXTURE_MAG_FILTER, gl_mag_filter);
            CHECK_GL_ERROR;

            glTexParameteri(gl_type, GL_TEXTURE_WRAP_S, GetOpenGLTextureWrap(texture->m_Sampler.m_AddressModeU));
            CHECK_GL_ERROR;

            glTexParameteri(gl_type, GL_TEXTURE_WRAP_T, GetOpenGLTextureWrap(texture->m_Sampler.m_AddressModeV));
            CHECK_GL_ERROR;

            if (IsTextureType3D(texture->m_Base.m_Type) || texture->m_Base.m_Type == TEXTURE_TYPE_TEXTURE_3D)
            {
                glTexParameteri(gl_type, DMGRAPHICS_TEXTURE_WRAP_R, GetOpenGLTextureWrap(texture->m_Sampler.m_AddressModeW));
                CHECK_GL_ERROR;
            }

            if (context->m_AnisotropySupport && texture->m_Sampler.m_MaxAnisotropy > 1.0f)
            {
                glTexParameterf(gl_type, GL_TEXTURE_MAX_ANISOTROPY_EXT,
                    dmMath::Min(texture->m_Sampler.m_MaxAnisotropy, context->m_MaxAnisotropy));
                CHECK_GL_ERROR;
            }
        }
    }

    static HTexture OpenGLNewTexture(HContext _context, const TextureCreationParams& params)
    {
        uint16_t num_texture_ids = 1;
        TextureType texture_type = params.m_Type;

        OpenGLContext* context = (OpenGLContext*) _context;

        // If an array texture was requested but we cannot create such textures,
        // we need to fallback to separate textures instead
        if (params.m_Type == TEXTURE_TYPE_2D_ARRAY && !context->m_TextureArraySupport)
        {
            num_texture_ids = params.m_Depth;
            texture_type    = TEXTURE_TYPE_2D;
        }

        HOpenglID* static_ids = (uint32_t*) malloc(num_texture_ids * sizeof(HOpenglID));
        GLuint* gl_texture_ids = (GLuint*) malloc(num_texture_ids * sizeof(GLuint));
        glGenTextures(num_texture_ids, gl_texture_ids);
        CHECK_GL_ERROR;
        for (uint16_t idx = 0; idx < num_texture_ids; ++idx)
        {
            static_ids[idx] = AddNewGLHandle(context, gl_texture_ids[idx]);
        }
        free(gl_texture_ids);

        OpenGLTexture* tex           = new OpenGLTexture();
        tex->m_Base.m_Type           = texture_type;
        tex->m_TextureIds            = static_ids;
        tex->m_Base.m_Width          = params.m_Width;
        tex->m_Base.m_Height         = params.m_Height;
        tex->m_Base.m_Depth          = params.m_Depth;
        tex->m_Base.m_NumTextureIds  = num_texture_ids;
        tex->m_Base.m_UsageHintFlags = params.m_UsageHintBits;
        tex->m_Base.m_PageCount      = params.m_LayerCount;

        if (params.m_OriginalWidth == 0)
        {
            tex->m_Base.m_OriginalWidth  = params.m_Width;
            tex->m_Base.m_OriginalHeight = params.m_Height;
        }
        else
        {
            tex->m_Base.m_OriginalWidth  = params.m_OriginalWidth;
            tex->m_Base.m_OriginalHeight = params.m_OriginalHeight;
        }

        tex->m_Base.m_MipMapCount    = 0;
        tex->m_AllocatedMipMapMask   = 0;
        memset(tex->m_AllocatedLevelSizes, 0, sizeof(tex->m_AllocatedLevelSizes));
        // A declared mip chain must remain complete across RGB and RGBA base uploads.
        tex->m_UseRGBAForRGB         = params.m_MipMapCount > 1;
        tex->m_Base.m_OriginalDepth  = params.m_OriginalDepth;
        tex->m_Base.m_Format         = TEXTURE_FORMAT_RGBA;
        dmAtomicStore32(&tex->m_Base.m_DataState, 0);
        tex->m_Base.m_ResourceSize = 0;
        tex->m_Base.m_Mip0ResourceSize = 0;

        SetSampler(context, &tex->m_Sampler, tex->m_Params.m_MinFilter, tex->m_Params.m_MagFilter, tex->m_Params.m_UWrap, tex->m_Params.m_VWrap, tex->m_Params.m_WWrap, 1.0f);
        tex->m_SamplerDirty = tex->m_Sampler;

        ApplySamplerState(context, tex);

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        return StoreAssetInContainer(context->m_BaseContext.m_AssetHandleContainer, tex, ASSET_TYPE_TEXTURE);
    }

    static void DoDeleteTexture(OpenGLContext* context, HTexture texture, bool delete_gl_handles)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);

        // Even if we check for validity when the texture was flagged for async deletion,
        // we can still end up in this state in very specific cases.
        if (tex != 0x0)
        {
            GLuint* handles = (GLuint*) malloc(tex->m_Base.m_NumTextureIds * sizeof(GLuint));
            for (uint16_t idx = 0; idx < tex->m_Base.m_NumTextureIds; ++idx)
            {
                handles[idx] = GetGLHandle(context, tex->m_TextureIds[idx]);
                CleanupGLHandle(context, tex->m_TextureIds[idx]);
            }

            if (delete_gl_handles)
            {
                glDeleteTextures(tex->m_Base.m_NumTextureIds, handles);
                CHECK_GL_ERROR;
            }

            free(handles);
            free(tex->m_TextureIds);
        }

        context->m_BaseContext.m_AssetHandleContainer.Release(texture);
        delete tex;
    }

    static int AsyncDeleteTextureProcess(HJobContext, HJob job, void* _context, void* data)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        DoDeleteTexture(context, (HTexture) data, true);
        return 0;
    }

    static void OpenGLDeleteTextureAsync(OpenGLContext* context, HTexture texture)
    {
        if (context->m_AsyncProcessingSupport)
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);

            Job job = {0};
            job.m_Process = AsyncDeleteTextureProcess;
            job.m_Callback = 0;
            job.m_Context = (void*) context;
            job.m_Data = (void*) (uintptr_t) texture;

            HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
            JobSystemPushJob(context->m_JobContext, hjob);
        }
        else
        {
            DoDeleteTexture(context, texture, true);
        }
    }

    static void PostDeleteTextures(OpenGLContext* context, bool force_delete)
    {
        DM_PROFILE("OpenGLPostDeleteTextures");

        if (force_delete)
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            uint32_t size = context->m_SetTextureAsyncState.m_PostDeleteTextures.Size();
            for (uint32_t i = 0; i < size; ++i)
            {
                DoDeleteTexture(context, context->m_SetTextureAsyncState.m_PostDeleteTextures[i], true);
            }

            context->m_SetTextureAsyncState.m_PostDeleteTextures.SetSize(0);
            return;
        }

        uint32_t i = 0;
        while(i < context->m_SetTextureAsyncState.m_PostDeleteTextures.Size())
        {
            HTexture texture = context->m_SetTextureAsyncState.m_PostDeleteTextures[i];
            if(!(dmGraphics::GetTextureStatusFlags((HContext) context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING))
            {
                OpenGLDeleteTextureAsync(context, texture);
                context->m_SetTextureAsyncState.m_PostDeleteTextures.EraseSwap(i);
            }
            else
            {
                ++i;
            }
        }
    }

    static void OpenGLDeleteTexture(HContext _context, HTexture texture)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(texture);
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        // We can only delete valid textures
        if (!IsAssetHandleValid(_context, texture))
        {
            return;
        }
        // If they're not uploaded yet, we cannot delete them
        if(dmGraphics::GetTextureStatusFlags(_context, texture) & dmGraphics::TEXTURE_STATUS_DATA_PENDING)
        {
            PushSetTextureAsyncDeleteTexture(context->m_SetTextureAsyncState, texture);
        }
        else if (dmAtomicLoadAcquire32(&context->m_DeleteContextRequested))
        {
            // The window owns the native GL objects once its share group is torn down.
            DoDeleteTexture(context, texture, false);
        }
        else
        {
            OpenGLDeleteTextureAsync(context, texture);
        }
    }

    static void OpenGLSetTextureParams(HContext _context, HTexture texture, TextureFilter minfilter, TextureFilter magfilter, TextureWrap uwrap, TextureWrap vwrap, TextureWrap wwrap, float max_anisotropy)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        if (tex == 0x0)
        {
            return;
        }

        SetSampler(context, &tex->m_SamplerDirty, minfilter, magfilter, uwrap, vwrap, wwrap, max_anisotropy);
    }

    // Called on worker thread
    static int AsyncProcessCallback(HJobContext, HJob job, void*, void*)
    {
        // CloseWindow waits for this worker before the active OpenGL context can be replaced.
        OpenGLContext* context = g_Context;
        OpenGLTextureUpload upload;
        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            upload = *context->m_PendingTextureUploads.Get(job);
            context->m_PendingTextureUploads.Erase(job);
        }

        // The auxiliary GL context stays current on the upload worker. Multiple upload workers
        // would need one context each or a mutex around binding, using and releasing a shared context.
        // The window handle must stay valid until the last worker releases its context.
        SetTexture((HContext) context, upload.m_Texture, upload.m_Params);
        glFlush();

        {
            DM_MUTEX_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, upload.m_Texture);
            int32_t data_state = dmAtomicGet32(&tex->m_Base.m_DataState);
            data_state &= ~(1 << upload.m_Params.m_MipMap);
            dmAtomicStore32(&tex->m_Base.m_DataState, data_state);
        }
        ReleaseOpenGLContext(context);
        return (int32_t) GetOpaqueHandle(upload.m_Texture);
    }

    // The job carries the callback, user data and 32-bit opaque texture ID through graphics teardown.
    static void AsyncCompleteCallback(HJobContext, HJob, JobSystemStatus status, void* callback, void* user_data, int result)
    {
        if (status == JOBSYSTEM_STATUS_FINISHED)
        {
            SetTextureAsyncCallback on_uploaded = (SetTextureAsyncCallback) callback;
            on_uploaded(MakeAssetHandle((HOpaqueHandle) result, ASSET_TYPE_TEXTURE), user_data);
        }
    }

    static void OpenGLSetTextureAsync(HContext _context, HTexture texture, const TextureParams& params, SetTextureAsyncCallback callback, void* user_data)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        if (context->m_AsyncProcessingSupport)
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
            if (!dmAtomicLoadAcquire32(&context->m_DeleteContextRequested))
            {
                OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
                int32_t data_state = dmAtomicGet32(&tex->m_Base.m_DataState);
                dmAtomicStore32(&tex->m_Base.m_DataState, data_state | (1 << params.m_MipMap));
                Job job = {};
                job.m_Process = AsyncProcessCallback;
                job.m_Callback = callback ? AsyncCompleteCallback : 0;
                job.m_Context = (void*) callback;
                job.m_Data = user_data;
                HJob hjob = JobSystemCreateJob(context->m_JobContext, &job);
                if (context->m_PendingTextureUploads.Full())
                {
                    context->m_PendingTextureUploads.OffsetCapacity(64);
                }

                OpenGLTextureUpload upload;
                upload.m_Texture = texture;
                upload.m_Params = params;
                context->m_PendingTextureUploads.Put(hjob, upload);
                dmAtomicIncrement32(&context->m_References);
                if (JobSystemPushJob(context->m_JobContext, hjob) == JOBSYSTEM_RESULT_OK)
                {
                    return;
                }

                dmAtomicDecrement32(&context->m_References);
                context->m_PendingTextureUploads.Erase(hjob);
                dmAtomicStore32(&tex->m_Base.m_DataState, data_state);
            }
        }
        else if (!dmAtomicLoadAcquire32(&context->m_DeleteContextRequested))
        {
            SetTexture(_context, texture, params);
        }

        if (callback)
        {
            callback(texture, user_data);
        }
    }

    // JG: We should deprecate / remove this function. It's not safe to return pointers like this.
    //     Instead, we should add functions (like we have for other APIs), that returns the actual underlying API object.
    //     Which in this case would be just an int. And perhaps functions that check for validity of the high-level texture.
    static HandleResult OpenGLGetTextureHandle(HTexture texture, void** out_handle)
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_Context->m_BaseContext.m_AssetHandleContainerMutex);
        OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(g_Context->m_BaseContext.m_AssetHandleContainer, texture);
        *out_handle = 0x0;

        if (!texture)
        {
            return HANDLE_RESULT_ERROR;
        }

        *out_handle = GetGLHandlePointer(g_Context, tex->m_TextureIds[0]);

        return HANDLE_RESULT_OK;
    }

    static TextureFormat GetTextureStorageFormat(const OpenGLTexture* texture, TextureFormat format)
    {
        return texture->m_UseRGBAForRGB && format == TEXTURE_FORMAT_RGB ? TEXTURE_FORMAT_RGBA : format;
    }

    static bool IsConvertibleColorFormat(TextureFormat format)
    {
        switch (format)
        {
            case TEXTURE_FORMAT_LUMINANCE:
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            case TEXTURE_FORMAT_RGB:
            case TEXTURE_FORMAT_RGBA:
            case TEXTURE_FORMAT_RGB_16BPP:
            case TEXTURE_FORMAT_RGBA_16BPP:
            case TEXTURE_FORMAT_RGB16F:
            case TEXTURE_FORMAT_RGB32F:
            case TEXTURE_FORMAT_RGBA16F:
            case TEXTURE_FORMAT_RGBA32F:
            case TEXTURE_FORMAT_R16F:
            case TEXTURE_FORMAT_RG16F:
            case TEXTURE_FORMAT_R32F:
            case TEXTURE_FORMAT_RG32F:
            {
                return true;
            }
            default:
            {
                return false;
            }
        }
    }

    // The GL objects of a texture are gone after a context loss, together with their storage
    static bool HasTextureStorage(OpenGLContext* context, const OpenGLTexture* tex)
    {
        for (uint16_t i = 0; i < tex->m_Base.m_NumTextureIds; ++i)
        {
            if (GetGLHandle(context, tex->m_TextureIds[i]) == 0)
            {
                return false;
            }
        }
        return true;
    }

    // The layers (array) or depth (3D) an upload covers, and where it starts
    static uint32_t GetUploadExtent(const OpenGLTexture* tex, const TextureParams& params, uint32_t* offset)
    {
        TextureType type = tex->m_Base.m_Type;
        if (type == TEXTURE_TYPE_2D_ARRAY || type == TEXTURE_TYPE_TEXTURE_2D_ARRAY)
        {
            *offset = params.m_Slice;
            return params.m_LayerCount;
        }
        if (IsTextureType3D(type) || type == TEXTURE_TYPE_TEXTURE_3D)
        {
            *offset = params.m_Z;
            return params.m_Depth;
        }
        *offset = 0;
        return 0;
    }

    static bool IsLevelAllocated(OpenGLContext* context, const OpenGLTexture* tex, uint8_t mipmap)
    {
        return mipmap < 16 && HasTextureStorage(context, tex) && (tex->m_AllocatedMipMapMask & (1u << mipmap));
    }

    // Whether an upload in this format can write into storage created for the format of the texture
    static bool IsUploadFormatCompatible(const OpenGLContext* context, TextureFormat format, const TextureParams& params)
    {
        // Desktop glTexSubImage converts non-integer colors into the existing storage.
        if (params.m_SubUpdate && !context->m_IsShaderLanguageGles &&
            IsConvertibleColorFormat(format) && IsConvertibleColorFormat(params.m_Format))
        {
            return true;
        }
        return format == params.m_Format ||
               (format == TEXTURE_FORMAT_RGB && params.m_Format == TEXTURE_FORMAT_RGBA) ||
               (format == TEXTURE_FORMAT_RGBA && params.m_Format == TEXTURE_FORMAT_RGB);
    }

    // Games upload texture arrays page by page (see resource.set_texture), so after a context loss the first whole
    // page of a level allocates the level again, with the size and format it had
    static bool IsPageOfLostLevel(OpenGLContext* context, const OpenGLTexture* tex, const TextureParams& params)
    {
        if (GetOpenGLTextureType(tex->m_Base.m_Type) != GL_TEXTURE_2D_ARRAY || params.m_MipMap >= 16 || IsLevelAllocated(context, tex, params.m_MipMap))
        {
            return false;
        }
        // The size of a level that never was allocated is zero
        const OpenGLTexture::LevelSize& size = tex->m_AllocatedLevelSizes[params.m_MipMap];
        return size.m_Extent != 0 && IsUploadFormatCompatible(context, tex->m_Base.m_Format, params) && params.m_DataSize != 0 &&
               params.m_X == 0 && params.m_Y == 0 && params.m_Width == size.m_Width && params.m_Height == size.m_Height &&
               params.m_LayerCount == 1 && params.m_Slice < size.m_Extent;
    }

    static void AllocateLostLevel(OpenGLTexture* tex, const TextureParams& params, GLint gl_internal_format, GLenum gl_format, GLenum gl_type)
    {
        const uint16_t page_count = tex->m_AllocatedLevelSizes[params.m_MipMap].m_Extent;
        if (IsTextureFormatCompressed(params.m_Format))
        {
            // Compressed levels can't be allocated without data
            const uint32_t data_size = params.m_DataSize * page_count;
            void* data = calloc(1, data_size);
            DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, gl_format, params.m_Width, params.m_Height, page_count, 0, data_size, data);
            free(data);
        }
        else
        {
            DMGRAPHICS_TEX_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, page_count, 0, gl_format, gl_type, 0);
        }
        CHECK_GL_ERROR;
        tex->m_AllocatedMipMapMask |= 1u << params.m_MipMap;
    }

    // A sub-update must stay within the storage of its level, which only a full upload of that level defines
    static bool IsSubUpdateValid(OpenGLContext* context, const OpenGLTexture* tex, const TextureParams& params)
    {
        if (!IsLevelAllocated(context, tex, params.m_MipMap))
        {
            return IsPageOfLostLevel(context, tex, params);
        }
        const OpenGLTexture::LevelSize& size = tex->m_AllocatedLevelSizes[params.m_MipMap];
        uint32_t offset;
        uint32_t extent = GetUploadExtent(tex, params, &offset);
        return params.m_X <= size.m_Width && params.m_Width <= size.m_Width - params.m_X &&
               params.m_Y <= size.m_Height && params.m_Height <= size.m_Height - params.m_Y &&
               offset <= size.m_Extent && extent <= size.m_Extent - offset;
    }

    static TextureFormat GetUploadStorageFormat(OpenGLContext* context, const OpenGLTexture* texture, const TextureParams& params)
    {
        if (params.m_SubUpdate && !IsSubUpdateValid(context, texture, params))
        {
            return TEXTURE_FORMAT_COUNT;
        }

        // GL defines each mip separately, but sampling requires a single internal format.
        // A lost level is allocated again with the format of the texture.
        TextureFormat format = params.m_Format;
        if ((texture->m_AllocatedMipMapMask && HasTextureStorage(context, texture) && (params.m_SubUpdate || params.m_MipMap)) ||
            (params.m_SubUpdate && IsPageOfLostLevel(context, texture, params)))
        {
            format = texture->m_Base.m_Format;
            if (!IsUploadFormatCompatible(context, format, params))
            {
                return TEXTURE_FORMAT_COUNT;
            }
        }
        return GetTextureStorageFormat(texture, format);
    }

    // GLES requires matching source and internal formats. Desktop GL converts RGB and RGBA itself.
    static bool RepackTextureUpload(const OpenGLTexture* texture, TextureFormat storage, TextureParams& params, dmArray<uint8_t>& data)
    {
        const uint32_t faces = texture->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP ? CUBEMAP_FACE_COUNT : 1;
        uint32_t slices = texture->m_Base.m_NumTextureIds;
        if (texture->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY)
        {
            slices = params.m_LayerCount;
        }
        else if (IsTextureType3D(texture->m_Base.m_Type))
        {
            slices = dmMath::Max(1u, (uint32_t) params.m_Depth);
        }

        const uint64_t count = (uint64_t) params.m_Width * params.m_Height * slices;
        if (count * faces > UINT32_MAX / 4)
        {
            return false;
        }
        if (params.m_Data && count)
        {
            // Cubemap faces may have trailing padding. Pack each converted face tightly.
            const uint32_t pixels = (uint32_t) count;
            const uint32_t src_size = pixels * (params.m_Format == TEXTURE_FORMAT_RGB ? 3 : 4);
            const uint32_t src_stride = params.m_DataSize ? params.m_DataSize : src_size;
            const uint32_t dst_stride = pixels * (storage == TEXTURE_FORMAT_RGBA ? 4 : 3);
            if (faces > 1 && src_stride < src_size)
            {
                return false;
            }

            data.SetCapacity(faces * dst_stride);
            data.SetSize(data.Capacity());
            for (uint32_t face = 0; face < faces; ++face)
            {
                const uint8_t* src = (const uint8_t*) params.m_Data + (size_t) face * src_stride;
                uint8_t* dst = data.Begin() + face * dst_stride;
                if (storage == TEXTURE_FORMAT_RGBA)
                {
                    RepackRGBToRGBA(pixels, (uint8_t*) src, dst);
                }
                else
                {
                    for (uint32_t i = 0; i < pixels; ++i)
                    {
                        memcpy(dst + 3 * i, src + 4 * i, 3);
                    }
                }
            }
            params.m_Data = data.Begin();
        }
        params.m_Format = storage;
        params.m_DataSize = GetTextureFormatDataSize(storage, params.m_Width, params.m_Height);
        return true;
    }

    static bool OpenGLIsTextureUploadValid(HContext _context, HTexture texture, const TextureParams& params)
    {
        OpenGLContext* context = (OpenGLContext*)_context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        const OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);
        return GetUploadStorageFormat(context, tex, params) != TEXTURE_FORMAT_COUNT;
    }

    static void OpenGLSetTexture(HContext _context, HTexture texture, const TextureParams& upload)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        DM_PROFILE(__FUNCTION__);
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_BaseContext.m_AssetHandleContainerMutex);
        OpenGLTexture* tex = GetAssetFromContainer<OpenGLTexture>(context->m_BaseContext.m_AssetHandleContainer, texture);

        if (upload.m_SubUpdate && !IsSubUpdateValid(context, tex, upload))
        {
            dmLogWarning("Skipped a texture sub-update of mip level %u: the level isn't allocated (or its content was lost with the graphics context), upload the whole level (or a whole page of a texture array) first", (uint32_t)upload.m_MipMap);
            return;
        }

        TextureParams params = upload;
        dmArray<uint8_t> data;
        const TextureFormat storage = GetUploadStorageFormat(context, tex, upload);
        if (storage == TEXTURE_FORMAT_COUNT ||
            (context->m_IsShaderLanguageGles && storage != upload.m_Format && !RepackTextureUpload(tex, storage, params, data)))
        {
            dmLogError("Cannot upload %s to OpenGL texture mip %u.", GetTextureFormatLiteral(upload.m_Format), upload.m_MipMap);
            return;
        }

        // Stencil textures are not supported
        assert(params.m_Format != TEXTURE_FORMAT_STENCIL);

        // Responsibility is on caller to not send in too big textures.
        assert(params.m_Width <= context->m_MaxTextureSize);
        assert(params.m_Height <= context->m_MaxTextureSize);

        const bool allocate_lost_level = upload.m_SubUpdate && IsPageOfLostLevel(context, tex, upload);

        int unpackAlignment = 4;
        /*
         * For RGB-textures the row-alignment may not be a multiple of 4.
         * OpenGL doesn't like this by default
         */
        if (params.m_Format != TEXTURE_FORMAT_RGBA && !IsTextureFormatCompressed(params.m_Format))
        {
            uint32_t bytes_per_row = params.m_Width * dmMath::Max(1U, GetTextureFormatBitsPerPixel(params.m_Format)/8);
            if (bytes_per_row % 4 == 0) {
                // Ok
            } else if (bytes_per_row % 2 == 0) {
                unpackAlignment = 2;
            } else {
                unpackAlignment = 1;
            }
        }

        if (unpackAlignment != 4)
        {
            glPixelStorei(GL_UNPACK_ALIGNMENT, unpackAlignment);
            CHECK_GL_ERROR;
        }

        GLenum type              = GetOpenGLTextureType(tex->m_Base.m_Type);
        GLenum gl_format         = 0;
        GLenum gl_type           = GL_UNSIGNED_BYTE; // only used of uncompressed formats
        GLint gl_internal_format = -1;               // only used for uncompressed formats

        GetOpenGLSetTextureParams(context, params.m_Format, gl_internal_format, gl_format, gl_type);

        if (!params.m_SubUpdate && storage != params.m_Format)
        {
            gl_internal_format = storage == TEXTURE_FORMAT_RGBA ? GL_RGBA : GL_RGB;
        }
        else if (allocate_lost_level && storage != params.m_Format)
        {
            GLenum storage_format;
            GLenum storage_type;
            GetOpenGLSetTextureParams(context, storage, gl_internal_format, storage_format, storage_type);
        }

        tex->m_Params = upload;

        if (!params.m_SubUpdate)
        {
            if (params.m_MipMap == 0)
            {
                // Only levels with matching storage still belong to this chain.
                if (GetTextureStorageFormat(tex, tex->m_Base.m_Format) != storage ||
                    tex->m_Base.m_Width != params.m_Width || tex->m_Base.m_Height != params.m_Height ||
                    (type == GL_TEXTURE_3D && tex->m_Base.m_Depth != params.m_Depth) ||
                    (type == GL_TEXTURE_2D_ARRAY && tex->m_Base.m_PageCount != params.m_LayerCount))
                {
                    tex->m_AllocatedMipMapMask = 0;
                    memset(tex->m_AllocatedLevelSizes, 0, sizeof(tex->m_AllocatedLevelSizes));
                    tex->m_Base.m_MipMapCount = 0;
                }

                tex->m_Base.m_Width  = params.m_Width;
                tex->m_Base.m_Height = params.m_Height;
                tex->m_Base.m_Depth  = params.m_Depth;
            }

            if (!params.m_MipMap || !tex->m_AllocatedMipMapMask)
            {
                tex->m_Base.m_Format = upload.m_Format;
                if (type == GL_TEXTURE_2D_ARRAY)
                {
                    tex->m_Base.m_PageCount = params.m_LayerCount;
                }
            }
            tex->m_Base.m_MipMapCount = dmMath::Max(tex->m_Base.m_MipMapCount, (uint8_t)(params.m_MipMap + 1));
            const uint32_t size = storage == upload.m_Format ? upload.m_DataSize : GetTextureFormatDataSize(storage, upload.m_Width, upload.m_Height);
            SetTextureResourceSize(&tex->m_Base, sizeof(OpenGLTexture), storage, params.m_MipMap == 0 ? size : 0, true);
        }

        SetSampler(context, &tex->m_SamplerDirty, params.m_MinFilter, params.m_MagFilter, params.m_UWrap, params.m_VWrap, params.m_WWrap, 1.0f);

        // Context restore: if the GL objects were lost, regenerate the names into the same slots
        // and re-apply the previously set sampler state to the fresh objects — they start with
        // default parameters (a mipmapped min filter), which would otherwise leave e.g. a
        // non-mipmapped texture incomplete (sampling as black).
        bool is_gl_handles_regenerated = false;
        for (uint16_t i = 0; i < tex->m_Base.m_NumTextureIds; ++i)
        {
            if (GetGLHandle(context, tex->m_TextureIds[i]) == 0)
            {
                EnsureGLTexture(context, tex->m_TextureIds[i]);
                is_gl_handles_regenerated = true;
            }
        }
        if (is_gl_handles_regenerated)
        {
            tex->m_AllocatedMipMapMask = 0;
            ApplySamplerState(context, tex);
        }

        for (int i = 0; i < tex->m_Base.m_NumTextureIds; ++i)
        {
            glBindTexture(type, GetGLHandle(context, tex->m_TextureIds[i]));
            CHECK_GL_ERROR;

            if (allocate_lost_level)
            {
                AllocateLostLevel(tex, params, gl_internal_format, gl_format, gl_type);
            }

            switch (params.m_Format)
            {
            case TEXTURE_FORMAT_LUMINANCE:
            case TEXTURE_FORMAT_LUMINANCE_ALPHA:
            case TEXTURE_FORMAT_DEPTH:
            case TEXTURE_FORMAT_RGB:
            case TEXTURE_FORMAT_RGBA:
            case TEXTURE_FORMAT_RGB_16BPP:
            case TEXTURE_FORMAT_RGBA_16BPP:
            case TEXTURE_FORMAT_RGB16F:
            case TEXTURE_FORMAT_RGB32F:
            case TEXTURE_FORMAT_RGBA16F:
            case TEXTURE_FORMAT_RGBA32F:
            case TEXTURE_FORMAT_R16F:
            case TEXTURE_FORMAT_R32F:
            case TEXTURE_FORMAT_RG16F:
            case TEXTURE_FORMAT_RG32F:
            case TEXTURE_FORMAT_R32UI:
                if (tex->m_Base.m_Type == TEXTURE_TYPE_2D || tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_2D)
                {
                    const char* p = (const char*) params.m_Data;
                    if (params.m_SubUpdate)
                    {
                        glTexSubImage2D(GL_TEXTURE_2D, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * i);
                    }
                    else
                    {
                        glTexImage2D(GL_TEXTURE_2D, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * i);
                    }
                    CHECK_GL_ERROR;
                }
                else if (tex->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY)
                {
                    assert(context->m_TextureArraySupport);
                    if (params.m_SubUpdate)
                    {
                        DMGRAPHICS_TEX_SUB_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, params.m_X, params.m_Y, params.m_Slice, params.m_Width, params.m_Height, params.m_LayerCount, gl_format, gl_type, params.m_Data);
                    }
                    else
                    {
                        DMGRAPHICS_TEX_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, params.m_LayerCount, 0, gl_format, gl_type, params.m_Data);
                    }
                    CHECK_GL_ERROR;
                }
                else if (tex->m_Base.m_Type == TEXTURE_TYPE_3D || tex->m_Base.m_Type == TEXTURE_TYPE_IMAGE_3D)
                {
                    assert(context->m_3DTextureSupport);
                    if (params.m_SubUpdate)
                    {
                        DMGRAPHICS_TEX_SUB_IMAGE_3D(GL_TEXTURE_3D, params.m_MipMap, params.m_X, params.m_Y, params.m_Z, params.m_Width, params.m_Height, params.m_Depth, gl_format, gl_type, params.m_Data);
                    }
                    else
                    {
                        DMGRAPHICS_TEX_IMAGE_3D(GL_TEXTURE_3D, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, params.m_Depth, 0, gl_format, gl_type, params.m_Data);
                    }
                    CHECK_GL_ERROR;
                }
                else if (tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP)
                {
                    assert(tex->m_Base.m_NumTextureIds == 1);
                    const char* p = (const char*) params.m_Data;
                    if (params.m_SubUpdate)
                    {
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 0);
                        CHECK_GL_ERROR;
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_X, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 1);
                        CHECK_GL_ERROR;
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 2);
                        CHECK_GL_ERROR;
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Y, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 3);
                        CHECK_GL_ERROR;
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Z, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 4);
                        CHECK_GL_ERROR;
                        glTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, gl_type, p + params.m_DataSize * 5);
                        CHECK_GL_ERROR;
                    }
                    else
                    {
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 0);
                        CHECK_GL_ERROR;
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_X, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 1);
                        CHECK_GL_ERROR;
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 2);
                        CHECK_GL_ERROR;
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Y, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 3);
                        CHECK_GL_ERROR;
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Z, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 4);
                        CHECK_GL_ERROR;
                        glTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z, params.m_MipMap, gl_internal_format, params.m_Width, params.m_Height, 0, gl_format, gl_type, p + params.m_DataSize * 5);
                        CHECK_GL_ERROR;
                    }
                }
                else
                {
                    assert(0);
                }
                break;

            case TEXTURE_FORMAT_RGB_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGB_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1:
            case TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1:
            case TEXTURE_FORMAT_RGB_ETC1:
            case TEXTURE_FORMAT_R_ETC2:
            case TEXTURE_FORMAT_RG_ETC2:
            case TEXTURE_FORMAT_RGBA_ETC2:
            case TEXTURE_FORMAT_RGBA_ASTC_4X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X4:
            case TEXTURE_FORMAT_RGBA_ASTC_5X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X5:
            case TEXTURE_FORMAT_RGBA_ASTC_6X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X5:
            case TEXTURE_FORMAT_RGBA_ASTC_8X6:
            case TEXTURE_FORMAT_RGBA_ASTC_8X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X5:
            case TEXTURE_FORMAT_RGBA_ASTC_10X6:
            case TEXTURE_FORMAT_RGBA_ASTC_10X8:
            case TEXTURE_FORMAT_RGBA_ASTC_10X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X10:
            case TEXTURE_FORMAT_RGBA_ASTC_12X12:
            case TEXTURE_FORMAT_RGB_BC1:
            case TEXTURE_FORMAT_RGBA_BC3:
            case TEXTURE_FORMAT_R_BC4:
            case TEXTURE_FORMAT_RG_BC5:
            case TEXTURE_FORMAT_RGBA_BC7:
                if (params.m_DataSize > 0)
                {
                    if (tex->m_Base.m_Type == TEXTURE_TYPE_2D)
                    {
                        if (params.m_SubUpdate)
                        {
                            glCompressedTexSubImage2D(GL_TEXTURE_2D, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, params.m_Data);
                        }
                        else
                        {
                            glCompressedTexImage2D(GL_TEXTURE_2D, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, params.m_Data);
                        }
                        CHECK_GL_ERROR;
                    }
                    else if (tex->m_Base.m_Type == TEXTURE_TYPE_2D_ARRAY)
                    {
                        if (params.m_SubUpdate)
                        {
                            DMGRAPHICS_COMPRESSED_TEX_SUB_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, params.m_X, params.m_Y, params.m_Slice, params.m_Width, params.m_Height, params.m_LayerCount, gl_format, params.m_DataSize, params.m_Data);
                        }
                        else
                        {
                            DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D(GL_TEXTURE_2D_ARRAY, params.m_MipMap, gl_format, params.m_Width, params.m_Height, params.m_LayerCount, 0, params.m_DataSize * params.m_LayerCount, params.m_Data);
                        }
                        CHECK_GL_ERROR;
                    }
                    else if (tex->m_Base.m_Type == TEXTURE_TYPE_3D)
                    {
                        if (params.m_SubUpdate)
                        {
                            DMGRAPHICS_COMPRESSED_TEX_SUB_IMAGE_3D(GL_TEXTURE_3D, params.m_MipMap, params.m_X, params.m_Y, params.m_Z, params.m_Width, params.m_Height, params.m_Depth, gl_format, params.m_DataSize, params.m_Data);
                        }
                        else
                        {
                            DMGRAPHICS_COMPRESSED_TEX_IMAGE_3D(GL_TEXTURE_3D, params.m_MipMap, gl_format, params.m_Width, params.m_Height, params.m_Depth, 0, params.m_DataSize * params.m_Depth, params.m_Data);
                        }
                        CHECK_GL_ERROR;
                    }
                    else if (tex->m_Base.m_Type == TEXTURE_TYPE_CUBE_MAP)
                    {
                        const char* p = (const char*) params.m_Data;
                        if (params.m_SubUpdate)
                        {
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 0);
                            CHECK_GL_ERROR;
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_X, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 1);
                            CHECK_GL_ERROR;
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 2);
                            CHECK_GL_ERROR;
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Y, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 3);
                            CHECK_GL_ERROR;
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Z, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 4);
                            CHECK_GL_ERROR;
                            glCompressedTexSubImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z, params.m_MipMap, params.m_X, params.m_Y, params.m_Width, params.m_Height, gl_format, params.m_DataSize, p + params.m_DataSize * 5);
                            CHECK_GL_ERROR;
                        }
                        else
                        {
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 0);
                            CHECK_GL_ERROR;
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_X, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 1);
                            CHECK_GL_ERROR;
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Y, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 2);
                            CHECK_GL_ERROR;
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Y, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 3);
                            CHECK_GL_ERROR;
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_Z, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 4);
                            CHECK_GL_ERROR;
                            glCompressedTexImage2D(GL_TEXTURE_CUBE_MAP_NEGATIVE_Z, params.m_MipMap, gl_format, params.m_Width, params.m_Height, 0, params.m_DataSize, p + params.m_DataSize * 5);
                            CHECK_GL_ERROR;
                        }
                    }
                    else
                    {
                        assert(0);
                    }
                }
                break;
            default:
                assert(0);
                break;
            }
        }

        glBindTexture(type, 0);
        CHECK_GL_ERROR;

        if (unpackAlignment != 4)
        {
            // Restore to default
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            CHECK_GL_ERROR;
        }

        if (!params.m_SubUpdate && params.m_MipMap < 16)
        {
            uint32_t offset;
            OpenGLTexture::LevelSize& size = tex->m_AllocatedLevelSizes[params.m_MipMap];
            size.m_Width  = params.m_Width;
            size.m_Height = params.m_Height;
            size.m_Extent = GetUploadExtent(tex, params, &offset);
            tex->m_AllocatedMipMapMask |= 1u << params.m_MipMap;
        }
    }

    static void OpenGLEnableTexture(HContext _context, uint32_t unit, uint8_t id_index, HTexture texture)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(GetAssetType(texture) == ASSET_TYPE_TEXTURE);
        assert(unit < DM_MAX_TEXTURE_UNITS);

        // Note: We just store the binding here. Binding the actual gl handle is done before rendering!
        OpenGLTextureBinding& binding = context->m_CurrentTextures[unit];
        binding.m_Texture = texture;
        binding.m_TextureIdIndex = id_index;
    }

    static void OpenGLDisableTexture(HContext _context, uint32_t unit, HTexture texture)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(unit < DM_MAX_TEXTURE_UNITS);

        // Note: We don't really need to unbind the gl handle here. The only thing that can happen
        //       is that if the render state is incorrectly set up from the engine, we might sample
        //       from the wrong texture (which all other adapters also do).
        OpenGLTextureBinding& binding = context->m_CurrentTextures[unit];
        binding.m_Texture = 0x0;
        binding.m_TextureIdIndex = 0;
    }

    static GLenum ReadPackedPixels(OpenGLContext* context, const ReadbackParams& params, GLenum format, GLenum type, void* buffer)
    {
        // GLES 2 only guarantees alignment. Native extensions can override row size or order.
        struct PackSetting
        {
            GLenum m_Name;
            GLint  m_Value;
            bool   m_Supported;
        };
        const bool pack_subimage = context->m_IsGles3Version || OpenGLIsExtensionSupported(&context->m_BaseContext, "GL_NV_pack_subimage");
        const PackSetting settings[] = {
            { GL_PACK_ALIGNMENT, 1, true },
#if defined(GL_PACK_SWAP_BYTES)
            // Emscripten exposes desktop enums even when the context is WebGL.
            { GL_PACK_SWAP_BYTES, 0, !context->m_IsShaderLanguageGles },
#endif
            { GL_PACK_ROW_LENGTH, 0, pack_subimage },
            { GL_PACK_SKIP_ROWS, 0, pack_subimage },
            { GL_PACK_SKIP_PIXELS, 0, pack_subimage },
            { GL_PACK_INVERT_MESA, 0, OpenGLIsExtensionSupported(&context->m_BaseContext, "GL_MESA_pack_invert") },
            { GL_PACK_REVERSE_ROW_ORDER_ANGLE, 0, OpenGLIsExtensionSupported(&context->m_BaseContext, "GL_ANGLE_pack_reverse_row_order") },
#if defined(DM_PLATFORM_MACOS)
            {
                GL_PACK_ROW_BYTES_APPLE, 0, OpenGLIsExtensionSupported(&context->m_BaseContext, "GL_APPLE_row_bytes")
            },
#endif
        };
        GLint previous[DM_ARRAY_SIZE(settings)] = {};
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(settings); ++i)
        {
            const PackSetting& setting = settings[i];
            if (setting.m_Supported)
            {
                glGetIntegerv(setting.m_Name, &previous[i]);
                if (previous[i] != setting.m_Value)
                {
                    glPixelStorei(setting.m_Name, setting.m_Value);
                }
            }
        }

        // A bound pixel pack buffer makes GL interpret the destination pointer as a byte offset.
        GLint pack_buffer = 0;
        if (context->m_IsGles3Version || OpenGLIsExtensionSupported(&context->m_BaseContext, "GL_NV_pixel_buffer_object"))
        {
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
            if (pack_buffer)
            {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
            }
        }

        glReadPixels(params.m_X, params.m_Y, params.m_Width, params.m_Height, format, type, buffer);
        const GLenum error = glGetError();
        if (pack_buffer)
        {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pack_buffer);
        }

        for (uint32_t i = 0; i < DM_ARRAY_SIZE(settings); ++i)
        {
            const PackSetting& setting = settings[i];
            if (setting.m_Supported && previous[i] != setting.m_Value)
            {
                glPixelStorei(setting.m_Name, previous[i]);
            }
        }

        return error;
    }

    // Query only after binding a complete read framebuffer. The implementation pair
    // depends on its attachment. The portable GLES alternatives return four channels.
    static TextureFormat GetOpenGLReadFormat(OpenGLContext* context, TextureFormat requested, GLenum& format, GLenum& type)
    {
        format = GL_RGBA;
        type = GL_UNSIGNED_BYTE;
        if (requested == TEXTURE_FORMAT_BGRA8U || requested == TEXTURE_FORMAT_RGBA)
        {
            return TEXTURE_FORMAT_RGBA;
        }

        if (requested == TEXTURE_FORMAT_LUMINANCE || requested == TEXTURE_FORMAT_LUMINANCE_ALPHA ||
            requested == TEXTURE_FORMAT_RGBA32UI)
        {
            return TEXTURE_FORMAT_COUNT;
        }

        GLint internal_format = 0;
        GetOpenGLSetTextureParams(context, requested, internal_format, format, type);
        if (!context->m_IsShaderLanguageGles || requested == TEXTURE_FORMAT_RGBA32F)
        {
            return requested;
        }

        GLint read_format = 0;
        GLint read_type = 0;
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_FORMAT, &read_format);
        glGetIntegerv(GL_IMPLEMENTATION_COLOR_READ_TYPE, &read_type);
        if (format == (GLenum)read_format && type == (GLenum)read_type)
        {
            return requested;
        }

        if (requested == TEXTURE_FORMAT_R32UI)
        {
            format = GL_RGBA_INTEGER;
            type = GL_UNSIGNED_INT;
            return TEXTURE_FORMAT_RGBA32UI;
        }

        format = GL_RGBA;
        if (type == GL_FLOAT || type == DMGRAPHICS_TYPE_HALF_FLOAT || type == DMGRAPHICS_TYPE_HALF_FLOAT_OES)
        {
            type = GL_FLOAT;
            return TEXTURE_FORMAT_RGBA32F;
        }

        type = GL_UNSIGNED_BYTE;
        return TEXTURE_FORMAT_RGBA;
    }

    static Result OpenGLReadbackPixels(HContext _context, const PixelReadback& read, void* buffer)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        const ReadbackParams& params = read.m_Params;
        OpenGLTexture* texture = read.m_Texture ? GetAssetFromContainer<OpenGLTexture>(_context->m_AssetHandleContainer, read.m_Texture) : 0;
        // GL can retain levels from before a resize, including gaps below the highest defined mip.
        if (read.m_Texture && (!texture || !texture->m_TextureIds || !texture->m_Base.m_NumTextureIds ||
                               !IsLevelAllocated(context, texture, params.m_MipMap)))
        {
            return RESULT_INVALID_ARGUMENT;
        }

        const GLenum texture_type = texture ? GetOpenGLTextureType(texture->m_Base.m_Type) : GL_TEXTURE_2D;
        const bool layered = texture_type == GL_TEXTURE_3D || texture_type == GL_TEXTURE_2D_ARRAY;
        if (layered && !PFN_glFramebufferTextureLayer)
        {
            return RESULT_NOT_SUPPORTED;
        }

        if (params.m_MipMap && !context->m_IsGles3Version && !OpenGLIsExtensionSupported(_context, "GL_OES_fbo_render_mipmap"))
        {
            return RESULT_NOT_SUPPORTED;
        }

        // Only errors from setting up and reading this framebuffer belong to this call.
        OpenGLClearGLError();
        // GLES 2 can expose separate framebuffer bindings without glReadBuffer.
        const bool separate = context->m_IsGles3Version ||
                              OpenGLIsExtensionSupported(_context, "GL_ANGLE_framebuffer_blit") ||
                              OpenGLIsExtensionSupported(_context, "GL_NV_framebuffer_blit") ||
                              OpenGLIsExtensionSupported(_context, "GL_APPLE_framebuffer_multisample");
        const GLenum read_target = separate ? GL_READ_FRAMEBUFFER : GL_FRAMEBUFFER;
        // The resolve texture may also be read directly through ReadTexture.
        const HRenderTarget active = context->m_CurrentRenderTarget;
        OpenGLRenderTarget* rt = texture && active ? GetAssetFromContainer<OpenGLRenderTarget>(_context->m_AssetHandleContainer, active) : 0;
        bool resolve = false;
        if (rt && rt->m_Base.m_SampleCount > 1)
        {
            for (uint32_t i = 0; i < MAX_BUFFER_COLOR_ATTACHMENTS; ++i)
            {
                if (rt->m_Base.m_TextureColor[i] == read.m_Texture || rt->m_Base.m_TextureColorResolve[i] == read.m_Texture)
                {
                    resolve = true;
                    break;
                }
            }
        }
        GLint previous_read_framebuffer = 0;
        GLint previous_draw_framebuffer = 0;
        glGetIntegerv(separate ? GL_READ_FRAMEBUFFER_BINDING : GL_FRAMEBUFFER_BINDING, &previous_read_framebuffer);
        if (resolve)
        {
            GLint previous_draw = 0;
            GLint previous_msaa_attachment = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_draw);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, GetGLHandle(context, rt->m_Id));
            glGetIntegerv(GL_READ_BUFFER, &previous_msaa_attachment);
            ResolveMultisampleRenderTarget(context, rt);
            PFN_glReadBuffer(previous_msaa_attachment);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous_draw);
        }

        // A temporary read FBO can select any mip, layer or face without changing
        // the attachment configuration of the render target used for drawing.
        GLuint framebuffer = 0;
        if (texture)
        {
            glGenFramebuffers(1, &framebuffer);
            if (!framebuffer)
            {
                glBindFramebuffer(read_target, previous_read_framebuffer);
                OpenGLClearGLError();
                return RESULT_ERROR;
            }
        }
        else
        {
            framebuffer = dmPlatform::OpenGLGetDefaultFramebufferId();
        }

        if (separate && !framebuffer)
        {
            // Some drivers return black if an offscreen draw framebuffer stays bound.
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous_draw_framebuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        else
        {
            glBindFramebuffer(read_target, framebuffer);
        }

        GLint previous_read_buffer = 0;
        if (PFN_glReadBuffer && !texture)
        {
            glGetIntegerv(GL_READ_BUFFER, &previous_read_buffer);
            PFN_glReadBuffer(framebuffer ? GL_COLOR_ATTACHMENT0 : GL_BACK);
        }

        // Mutable textures can have only part of the mip chain uploaded. Make the
        // requested level the base so framebuffer completeness does not depend on other levels.
        const GLuint id = texture ? GetGLHandle(context, texture->m_TextureIds[0]) : 0;
        const bool restrict_mip = params.m_MipMap && context->m_IsGles3Version;
        GLint previous_texture = 0;
        GLint base_level = 0;
        GLint max_level = 0;
        if (restrict_mip)
        {
            GLenum binding = GL_TEXTURE_BINDING_2D;
            switch (texture_type)
            {
                case GL_TEXTURE_CUBE_MAP: binding = GL_TEXTURE_BINDING_CUBE_MAP; break;
                case GL_TEXTURE_3D:       binding = GL_TEXTURE_BINDING_3D; break;
                case GL_TEXTURE_2D_ARRAY: binding = GL_TEXTURE_BINDING_2D_ARRAY; break;
            }

            glGetIntegerv(binding, &previous_texture);
            glBindTexture(texture_type, id);
            glGetTexParameteriv(texture_type, GL_TEXTURE_BASE_LEVEL, &base_level);
            glGetTexParameteriv(texture_type, GL_TEXTURE_MAX_LEVEL, &max_level);
            glTexParameteri(texture_type, GL_TEXTURE_BASE_LEVEL, params.m_MipMap);
            glTexParameteri(texture_type, GL_TEXTURE_MAX_LEVEL, params.m_MipMap);
        }

        Result result = RESULT_OK;
        GLenum format = 0;
        GLenum type = 0;
        PixelReadback slice = read;
        slice.m_SliceCount = 1;
        PixelReadbackLayout layout;
        dmArray<uint8_t> staging;
        for (uint32_t i = 0; i < read.m_SliceCount; ++i)
        {
            if (texture)
            {
                if (layered)
                {
                    PFN_glFramebufferTextureLayer(read_target, GL_COLOR_ATTACHMENT0, id, params.m_MipMap, params.m_Z + params.m_Slice + i);
                }
                else
                {
                    const GLenum face = texture_type == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + params.m_Slice : GL_TEXTURE_2D;
                    glFramebufferTexture2D(read_target, GL_COLOR_ATTACHMENT0, face, id, params.m_MipMap);
                }
                if (glCheckFramebufferStatus(read_target) != GL_FRAMEBUFFER_COMPLETE)
                {
                    OpenGLClearGLError();
                    result = RESULT_NOT_SUPPORTED;
                    break;
                }
            }

            if (i == 0)
            {
                const TextureFormat storage = GetOpenGLReadFormat(context, read.m_Format, format, type);
                if (storage == TEXTURE_FORMAT_COUNT)
                {
                    result = RESULT_NOT_SUPPORTED;
                    break;
                }

                layout = GetReadbackLayout(slice, storage, 1, 1);
                if (layout.m_RowPitch != read.m_RowSize)
                {
                    // Reuse a single expanded slice regardless of array or volume depth.
                    if (layout.m_BufferSize > UINT32_MAX)
                    {
                        result = RESULT_NOT_SUPPORTED;
                        break;
                    }

                    staging.SetCapacity((uint32_t)layout.m_BufferSize);
                    staging.SetSize(staging.Capacity());
                }
            }

            uint8_t* pixels = (uint8_t*)buffer + i * read.m_RowSize * params.m_Height;
            uint8_t* source = staging.Empty() ? pixels : staging.Begin();
            const GLenum error = ReadPackedPixels(context, params, format, type, source);
            if (error != GL_NO_ERROR)
            {
                result = error == GL_INVALID_OPERATION || error == GL_INVALID_ENUM ? RESULT_NOT_SUPPORTED : RESULT_ERROR;
                break;
            }

            CopyReadback(slice, layout, source, pixels);
        }

        if (restrict_mip)
        {
            glTexParameteri(texture_type, GL_TEXTURE_BASE_LEVEL, base_level);
            glTexParameteri(texture_type, GL_TEXTURE_MAX_LEVEL, max_level);
            glBindTexture(texture_type, previous_texture);
        }
        if (PFN_glReadBuffer && !texture)
        {
            PFN_glReadBuffer(previous_read_buffer);
        }
        glBindFramebuffer(read_target, previous_read_framebuffer);
        if (previous_draw_framebuffer)
        {
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, previous_draw_framebuffer);
        }
        if (texture)
        {
            glDeleteFramebuffers(1, &framebuffer);
        }
        return result;
    }

    static void OpenGLEnableState(HContext _context, State state)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
    #if !defined(GL_ES_VERSION_2_0)
        if (state == STATE_ALPHA_TEST)
        {
            dmLogOnceWarning("Enabling the graphics.STATE_ALPHA_TEST state is not supported in this OpenGL version.");
            return;
        }
    #endif
        SetPipelineStateValue(context->m_PipelineStateDirty, state, 1);
    }

    static void OpenGLDisableState(HContext _context, State state)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
    #if !defined(GL_ES_VERSION_2_0)
        if (state == STATE_ALPHA_TEST)
        {
            dmLogOnceWarning("Disabling the graphics.STATE_ALPHA_TEST state is not supported in this OpenGL version.");
            return;
        }
    #endif
        SetPipelineStateValue(context->m_PipelineStateDirty, state, 0);
    }

    static void OpenGLSetBlendFunc(HContext _context, BlendFactor source_factor, BlendFactor destinaton_factor)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;

        context->m_PipelineStateDirty.m_BlendSrcFactor      = source_factor;
        context->m_PipelineStateDirty.m_BlendDstFactor      = destinaton_factor;
        context->m_PipelineStateDirty.m_BlendSrcFactorAlpha = source_factor;
        context->m_PipelineStateDirty.m_BlendDstFactorAlpha = destinaton_factor;
        context->m_PipelineStateDirty.m_BlendEquationColor  = BLEND_EQUATION_ADD;
        context->m_PipelineStateDirty.m_BlendEquationAlpha  = BLEND_EQUATION_ADD;
    }

    static void OpenGLSetBlendFuncSeparate(HContext _context, BlendFactor src_factor_color, BlendFactor dst_factor_color, BlendFactor src_factor_alpha, BlendFactor dst_factor_alpha)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;

        context->m_PipelineStateDirty.m_BlendSrcFactor      = src_factor_color;
        context->m_PipelineStateDirty.m_BlendDstFactor      = dst_factor_color;
        context->m_PipelineStateDirty.m_BlendSrcFactorAlpha = src_factor_alpha;
        context->m_PipelineStateDirty.m_BlendDstFactorAlpha = dst_factor_alpha;
    }

    static void OpenGLSetBlendEquationSeparate(HContext _context, BlendEquation equation_color, BlendEquation equation_alpha)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;

        context->m_PipelineStateDirty.m_BlendEquationColor  = equation_color;
        context->m_PipelineStateDirty.m_BlendEquationAlpha  = equation_alpha;
    }

    static void OpenGLSetColorMask(HContext _context, bool red, bool green, bool blue, bool alpha)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);

        uint8_t write_mask = red   ? DM_GRAPHICS_STATE_WRITE_R : 0;
        write_mask        |= green ? DM_GRAPHICS_STATE_WRITE_G : 0;
        write_mask        |= blue  ? DM_GRAPHICS_STATE_WRITE_B : 0;
        write_mask        |= alpha ? DM_GRAPHICS_STATE_WRITE_A : 0;
        context->m_PipelineStateDirty.m_WriteColorMask = write_mask;
    }

    static void OpenGLSetDepthMask(HContext _context, bool enable_mask)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_PipelineStateDirty.m_WriteDepth = enable_mask;
    }

    static void OpenGLSetDepthFunc(HContext _context, CompareFunc func)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_PipelineStateDirty.m_DepthTestFunc = func;
    }

    static void OpenGLSetScissor(HContext _context, int32_t x, int32_t y, int32_t width, int32_t height)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_ScissorRectDirty[0] = x;
        context->m_ScissorRectDirty[1] = y;
        context->m_ScissorRectDirty[2] = width;
        context->m_ScissorRectDirty[3] = height;
    }

    static void OpenGLSetStencilMask(HContext _context, uint32_t mask)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_PipelineStateDirty.m_StencilWriteMask = mask;
    }

    static void OpenGLSetStencilFunc(HContext _context, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        context->m_PipelineStateDirty.m_StencilFrontTestFunc = (uint8_t) func;
        context->m_PipelineStateDirty.m_StencilBackTestFunc  = (uint8_t) func;
        context->m_PipelineStateDirty.m_StencilReference     = (uint8_t) ref;
        context->m_PipelineStateDirty.m_StencilCompareMask   = (uint8_t) mask;
    }

    static void OpenGLSetStencilFuncSeparate(HContext _context, FaceType face_type, CompareFunc func, uint32_t ref, uint32_t mask)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        if (face_type == FACE_TYPE_BACK)
        {
            context->m_PipelineStateDirty.m_StencilBackTestFunc = (uint8_t) func;
        }
        else
        {
            context->m_PipelineStateDirty.m_StencilFrontTestFunc = (uint8_t) func;
        }
        context->m_PipelineStateDirty.m_StencilReference   = (uint8_t) ref;
        context->m_PipelineStateDirty.m_StencilCompareMask = (uint8_t) mask;
    }

    static void OpenGLSetStencilOp(HContext _context, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        context->m_PipelineStateDirty.m_StencilFrontOpFail      = sfail;
        context->m_PipelineStateDirty.m_StencilFrontOpDepthFail = dpfail;
        context->m_PipelineStateDirty.m_StencilFrontOpPass      = dppass;
        context->m_PipelineStateDirty.m_StencilBackOpFail       = sfail;
        context->m_PipelineStateDirty.m_StencilBackOpDepthFail  = dpfail;
        context->m_PipelineStateDirty.m_StencilBackOpPass       = dppass;
    }

    static void OpenGLSetStencilOpSeparate(HContext _context, FaceType face_type, StencilOp sfail, StencilOp dpfail, StencilOp dppass)
    {
        assert(_context);
        OpenGLContext* context = (OpenGLContext*) _context;
        if (face_type == FACE_TYPE_BACK)
        {
            context->m_PipelineStateDirty.m_StencilBackOpFail       = sfail;
            context->m_PipelineStateDirty.m_StencilBackOpDepthFail  = dpfail;
            context->m_PipelineStateDirty.m_StencilBackOpPass       = dppass;
        }
        else
        {
            context->m_PipelineStateDirty.m_StencilFrontOpFail      = sfail;
            context->m_PipelineStateDirty.m_StencilFrontOpDepthFail = dpfail;
            context->m_PipelineStateDirty.m_StencilFrontOpPass      = dppass;
        }
    }

    static void OpenGLSetCullFace(HContext _context, FaceType face_type)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_PipelineStateDirty.m_CullFaceType = face_type;
    }

    static void OpenGLSetFaceWinding(HContext _context, FaceWinding face_winding)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        context->m_PipelineStateDirty.m_FaceWinding = face_winding;
    }

    static void OpenGLSetPolygonOffset(HContext _context, float factor, float units)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        assert(context);
        glPolygonOffset(factor, units);
        CHECK_GL_ERROR;
        context->m_PolygonOffsetFactor = factor;
        context->m_PolygonOffsetUnits  = units;
    }

    // DMSDK
    uint32_t OpenGLGetRenderTargetId(HContext _context, HRenderTarget render_target)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        OpenGLRenderTarget* rt = GetAssetFromContainer<OpenGLRenderTarget>(context->m_BaseContext.m_AssetHandleContainer, render_target);
        return GetGLHandle(context, rt->m_Id);
    }

    static void OpenGLInvalidateGraphicsHandles(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_GLHandlesData.m_Mutex);
#if defined(__EMSCRIPTEN__)
        for (uint32_t i = 0; i < context->m_GLHandlesData.m_AllGLHandles.Size(); ++i)
        {
            if (context->m_GLHandlesData.m_AllGLHandles[i] != 0)
            {
                dmGraphicsForgetGLObject(context->m_GLHandlesData.m_AllGLHandles[i]);
            }
        }
#endif

        // Set all handles to 0. It indicates that handles not valid.
        memset(context->m_GLHandlesData.m_AllGLHandles.Begin(), 0, (context->m_GLHandlesData.m_AllGLHandles.End() - context->m_GLHandlesData.m_AllGLHandles.Begin()) * sizeof(uint32_t));
        context->m_GLHandlesGeneration++;

#if defined(__EMSCRIPTEN__)
        // Extension objects are invalidated together with a lost WebGL context. Re-fetch them as soon as it is
        // restored: the game can create textures and render targets that need them before the reload starts.
        if (!IsNativeContextLost())
        {
            OpenGLEnableWebGLExtensions();
        }
#endif
    }

    static void OpenGLRecreateGraphicsHandles(HContext _context)
    {
        OpenGLContext* context = (OpenGLContext*) _context;

        // Resource-backed objects (textures, programs, buffers) are regenerated in place by their own
        // recreate paths. Here we only restore objects the resource layer never touches, with the
        // code that creates them at initialization. A live VAO is kept by a reload without a loss.
        EnsureGLVertexArray(context, context->m_GlobalVAO);
        context->m_PipelineStateUnknown = 1;

        // Their setters call GL directly, past the pipeline state
        glViewport(context->m_ViewportRect[0], context->m_ViewportRect[1], context->m_ViewportRect[2], context->m_ViewportRect[3]);
        CHECK_GL_ERROR;
        glPolygonOffset(context->m_PolygonOffsetFactor, context->m_PolygonOffsetUnits);
        CHECK_GL_ERROR;

        // Render targets (and the attachment storage they own) are restored wholesale — runtime-created
        // ones have no resource recreate path, and their contents are transient. This runs before the
        // reload worklist re-uploads any resource content.
        OpenGLRestoreRenderTargets(context);
    }

    // WebGL context events reach the render layer from the canvas event handlers instead.
    static ContextEvent OpenGLPollContextEvent(HContext context)
    {
        return CONTEXT_EVENT_NONE;
    }

    static void OpenGLGetViewport(HContext _context, int32_t* x, int32_t* y, uint32_t* width, uint32_t* height)
    {
        OpenGLContext* context = (OpenGLContext*) _context;
        *x = context->m_ViewportRect[0];
        *y = context->m_ViewportRect[1];
        *width = context->m_ViewportRect[2];
        *height = context->m_ViewportRect[3];
    }

    GLenum TEXTURE_UNIT_NAMES[32] =
    {
        GL_TEXTURE0,
        GL_TEXTURE1,
        GL_TEXTURE2,
        GL_TEXTURE3,
        GL_TEXTURE4,
        GL_TEXTURE5,
        GL_TEXTURE6,
        GL_TEXTURE7,
        GL_TEXTURE8,
        GL_TEXTURE9,
        GL_TEXTURE10,
        GL_TEXTURE11,
        GL_TEXTURE12,
        GL_TEXTURE13,
        GL_TEXTURE14,
        GL_TEXTURE15,
        GL_TEXTURE16,
        GL_TEXTURE17,
        GL_TEXTURE18,
        GL_TEXTURE19,
        GL_TEXTURE20,
        GL_TEXTURE21,
        GL_TEXTURE22,
        GL_TEXTURE23,
        GL_TEXTURE24,
        GL_TEXTURE25,
        GL_TEXTURE26,
        GL_TEXTURE27,
        GL_TEXTURE28,
        GL_TEXTURE29,
        GL_TEXTURE30,
        GL_TEXTURE31
    };

    static GraphicsAdapterFunctionTable OpenGLRegisterFunctionTable()
    {
        GraphicsAdapterFunctionTable fn_table = {};
        DM_REGISTER_GRAPHICS_FUNCTION_TABLE(fn_table, OpenGL);
#ifdef DM_HAVE_OPENGL_COMPUTE_SUPPORT
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, OpenGL, GetBoundUniformBuffer);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, OpenGL, GetBoundStorageBuffer);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, OpenGL, GetStorageBufferVertexView);
        DM_REGISTER_GRAPHICS_FUNCTION(fn_table, OpenGL, DrawElementsIndirect);
#endif
        return fn_table;
    }
}
