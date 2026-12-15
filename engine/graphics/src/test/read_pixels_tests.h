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

#ifndef DM_READ_PIXELS_TESTS_H
#define DM_READ_PIXELS_TESTS_H

#include <string.h>
#include <dlib/array.h>
#include <dlib/log.h>
#include "../graphics.h"
#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
#include <platform/window.hpp>
#include "../opengl/graphics_opengl_defines.h"
#endif

// Compare vertically offset crops, including both edges, with a full read.
// This catches origin, row order, row pitch and writes beyond the requested size.
static bool CheckReadPixelsRegions(dmGraphics::HContext context, uint32_t width, uint32_t height, const uint8_t* expected_pixels)
{
    dmArray<uint8_t> full;
    if (!expected_pixels)
    {
        full.SetCapacity(width * height * 4);
        full.SetSize(full.Capacity());
        memset(full.Begin(), 0, full.Size());
        dmGraphics::ReadPixels(context, 0, 0, width, height, full.Begin(), full.Size());
        expected_pixels = full.Begin();
    }
    const uint32_t crop_width = width > 13 ? 13 : width;
    const uint32_t crop_height = height > 3 ? 3 : 1;
    const uint32_t x = (width - crop_width) / 2;
    const uint32_t ys[] = { 0, (height - crop_height) / 2, height - crop_height };
    dmArray<uint8_t> crop;
    crop.SetCapacity(crop_width * crop_height * 4 + 16);
    crop.SetSize(crop.Capacity());
    for (uint32_t i = 0; i < 3; ++i)
    {
        memset(crop.Begin(), 0xa5, crop.Size());
        dmGraphics::ReadPixels(context, x, ys[i], crop_width, crop_height, crop.Begin(), crop.Size());
        for (uint32_t row = 0; row < crop_height; ++row)
        {
            const uint8_t* expected = expected_pixels + ((height - ys[i] - crop_height + row) * width + x) * 4;
            if (memcmp(expected, crop.Begin() + row * crop_width * 4, crop_width * 4))
            {
                dmLogError("ReadPixels crop mismatch at y=%u, row=%u", ys[i], row);
                return false;
            }
        }
        for (uint32_t j = crop_width * crop_height * 4; j < crop.Size(); ++j)
            if (crop[j] != 0xa5) return false;
    }
    return true;
}

#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
#if defined(GL_DOUBLEBUFFER)
// A remapped COLOR0 follows the mask of the output that actually writes to it.
static bool CheckRemappedColorMask(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
{
    using namespace dmGraphics;
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    if (major < 3)
    {
        return true;
    }

    PFNGLDRAWBUFFERSPROC draw_buffers = (PFNGLDRAWBUFFERSPROC) dmPlatform::GetProcAddress(GetWindow(context), "glDrawBuffers");
    PFNGLCOLORMASKIPROC color_mask = (PFNGLCOLORMASKIPROC) dmPlatform::GetProcAddress(GetWindow(context), "glColorMaski");
    if (!draw_buffers || !color_mask)
    {
        return false;
    }

    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    const GLenum remapped[] = { GL_NONE, GL_COLOR_ATTACHMENT0 };
    const GLenum original[] = { GL_COLOR_ATTACHMENT0, GL_NONE };
    ReadbackParams sample = { 0, 0, 1, 1 };
    bool valid = true;
    for (GLuint masked = 0; masked < 2; ++masked)
    {
        SetRenderTarget(context, target, transient);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);
        SetRenderTarget(context, 0, RenderTargetBindingParams());
        SetRenderTarget(context, target, RenderTargetBindingParams());
        draw_buffers(2, remapped);
        color_mask(masked, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1.0f, 0);
        color_mask(masked, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        draw_buffers(2, original);

        uint8_t pixel[4] = {};
        const ReadbackResult result = GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel));
        if (masked == 1)
        {
            valid &= result == READBACK_RESULT_UNSUPPORTED;
        }
        else
        {
            valid &= result == READBACK_RESULT_OK && pixel[1] == 255;
        }
    }

    return valid;
}

// COLOR1 limits the width and depth limits the height of this desktop GL framebuffer.
static bool CheckMixedAttachmentSizes(dmGraphics::HContext context, dmGraphics::HRenderTarget restore_target, dmGraphics::RenderTargetCreationParams params)
{
    using namespace dmGraphics;
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    if (major < 3 && !IsExtensionSupported(context, "GL_ARB_framebuffer_object"))
    {
        return true;
    }

    params.m_ColorBufferCreationParams[1].m_Width = params.m_ColorBufferParams[1].m_Width = 8;
    params.m_DepthBufferCreationParams.m_Width = params.m_DepthBufferParams.m_Width = 16;
    params.m_DepthBufferCreationParams.m_Height = params.m_DepthBufferParams.m_Height = 8;
    params.m_DepthBufferParams.m_Format = TEXTURE_FORMAT_DEPTH;
    const uint32_t colors = BUFFER_TYPE_COLOR0_BIT | BUFFER_TYPE_COLOR1_BIT;
    HRenderTarget target = NewRenderTarget(context, colors | BUFFER_TYPE_DEPTH_BIT, params);
    if (!target)
    {
        return false;
    }

    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    SetRenderTarget(context, target, transient);
    Clear(context, colors, 0, 255, 0, 255, 1, 0);
    SetRenderTarget(context, restore_target, RenderTargetBindingParams());
    SetRenderTarget(context, target, RenderTargetBindingParams());

    const ReadbackParams corner = { 7, 7, 1, 1 };
    uint8_t pixel[4] = { 0xa5, 0xa5, 0xa5, 0xa5 };
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 8, 7, 1, 1);
    Clear(context, colors, 255, 0, 0, 255, 1, 0);
    bool valid = GetRenderTargetPixels(context, target, corner, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    SetScissor(context, 7, 8, 1, 1);
    Clear(context, colors, 255, 0, 0, 255, 1, 0);
    valid &= GetRenderTargetPixels(context, target, corner, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    valid &= pixel[0] == 0xa5;
    SetScissor(context, 7, 7, 1, 1);
    Clear(context, colors, 255, 0, 0, 255, 1, 0);
    DisableState(context, STATE_SCISSOR_TEST);
    valid &= GetRenderTargetPixels(context, target, corner, pixel, sizeof(pixel)) == READBACK_RESULT_OK;
    valid &= pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 255 && pixel[3] == 255;

    SetRenderTarget(context, restore_target, RenderTargetBindingParams());

    // Reject a read outside the shared width and a crop crossing the shared height.
    const ReadbackParams outside = { 8, 7, 1, 1 };
    const ReadbackParams partial = { 7, 7, 1, 2 };
    const uint8_t expected[] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    uint8_t crop[sizeof(expected)];
    memcpy(crop, expected, sizeof(crop));
    const LogSeverity level = dmLogGetLevel();
    dmLogSetLevel(LOG_SEVERITY_FATAL);
    valid &= GetRenderTargetPixels(context, target, outside, crop, sizeof(crop)) == READBACK_RESULT_INVALID_ARGUMENT;
    valid &= GetRenderTargetPixels(context, target, partial, crop, sizeof(crop)) == READBACK_RESULT_INVALID_ARGUMENT;
    dmLogSetLevel(level);
    valid &= memcmp(crop, expected, sizeof(crop)) == 0;
    DeleteRenderTarget(context, target);
    return valid;
}

// A native draw binding redirects writes, while an independent read binding must not.
static bool CheckNativeDrawFramebuffer(dmGraphics::HContext context, dmGraphics::HRenderTarget target, dmGraphics::HRenderTarget other)
{
    using namespace dmGraphics;
    PFNGLBINDFRAMEBUFFERPROC bind_framebuffer = (PFNGLBINDFRAMEBUFFERPROC) dmPlatform::GetProcAddress(GetWindow(context), "glBindFramebuffer");
    if (!bind_framebuffer)
    {
        return false;
    }

    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    SetRenderTarget(context, target, transient);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 255, 0, 0, 255, 1.0f, 0);

    GLint other_fbo = 0, target_fbo = 0;
    SetRenderTarget(context, other, RenderTargetBindingParams());
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &other_fbo);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &target_fbo);

    bind_framebuffer(GL_DRAW_FRAMEBUFFER, other_fbo);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1.0f, 0);
    bind_framebuffer(GL_DRAW_FRAMEBUFFER, target_fbo);

    const ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = {};
    bool valid = GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    valid &= GetRenderTargetPixels(context, other, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK && pixel[1] == 255;

    bind_framebuffer(GL_READ_FRAMEBUFFER, other_fbo);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 0, 255, 255, 1.0f, 0);
    valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK && pixel[0] == 255;
    GLint read_fbo = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
    valid &= read_fbo == other_fbo;
    memset(pixel, 0, sizeof(pixel));
    ReadPixels(context, 0, 0, 1, 1, pixel, sizeof(pixel));
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read_fbo);
    valid &= read_fbo == other_fbo && pixel[0] == 255;
    bind_framebuffer(GL_READ_FRAMEBUFFER, target_fbo);
    if (!valid)
    {
        dmLogError("Unexpected COLOR0 readback with separate native read and draw framebuffers.");
    }

    return valid;
}

// Window reads must use the back buffer and preserve the caller's read buffer
// even when the read and draw framebuffers differ.
static bool CheckWindowReadBuffer(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
{
    using namespace dmGraphics;
    PFNGLBINDFRAMEBUFFERPROC bind_framebuffer = (PFNGLBINDFRAMEBUFFERPROC) dmPlatform::GetProcAddress(GetWindow(context), "glBindFramebuffer");
    if (!bind_framebuffer)
    {
        dmLogError("Cannot test window readback because glBindFramebuffer is unavailable.");
        return false;
    }

    SetRenderTarget(context, 0, RenderTargetBindingParams());
    GLint previous = 0;
    glGetIntegerv(GL_READ_BUFFER, &previous);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 113, 45, 217, 255, 1.0f, 0);

    const GLenum buffers[] = { GL_FRONT, GL_NONE };
    const uint8_t expected[] = { 217, 45, 113, 255 };
    ReadbackParams sample = { 0, 0, 1, 1 };
    bool valid = true;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(buffers); ++i)
    {
        glReadBuffer(buffers[i]);
        SetRenderTarget(context, target, RenderTargetBindingParams());

        // An extension can read the window while the engine draws offscreen.
        bind_framebuffer(GL_READ_FRAMEBUFFER, 0);
        GLint draw_framebuffer = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &draw_framebuffer);

        uint8_t pixel[4] = {};
        const ReadbackResult result = GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel));

        GLint restored_read = 0;
        GLint restored_draw = 0;
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &restored_read);
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &restored_draw);
        if (restored_read != 0 || restored_draw != draw_framebuffer)
        {
            dmLogError("Window read restored read and draw framebuffers %d and %d. Expected 0 and %d.",
                       restored_read, restored_draw, draw_framebuffer);
            valid = false;
        }

        SetRenderTarget(context, 0, RenderTargetBindingParams());
        GLint restored = 0;
        glGetIntegerv(GL_READ_BUFFER, &restored);
        if (result != READBACK_RESULT_OK || memcmp(pixel, expected, sizeof(pixel)) || (GLenum)restored != buffers[i])
        {
            dmLogError("Window read with GL_READ_BUFFER 0x%x returned %d and BGRA (%u, %u, %u, %u), restored 0x%x",
                       buffers[i], result, pixel[0], pixel[1], pixel[2], pixel[3], restored);
            valid = false;
        }
    }

    glReadBuffer(previous);
    SetRenderTarget(context, target, RenderTargetBindingParams());
    return valid;
}

#endif

// An odd-width read must produce tightly packed rows and restore the caller's pixel pack state.
static bool CheckPixelPackState(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
{
    using namespace dmGraphics;
    const GLenum names[] = { GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS };
    const GLint values[] = { 8, 3, 1, 1 };
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    const uint32_t count = major >= 3 || IsExtensionSupported(context, "GL_NV_pack_subimage") ? DM_ARRAY_SIZE(names) : 1;
    GLint previous[DM_ARRAY_SIZE(names)];
    for (uint32_t i = 0; i < count; ++i)
    {
        glGetIntegerv(names[i], &previous[i]);
        glPixelStorei(names[i], values[i]);
    }

#if defined(DM_PLATFORM_MACOS)
    // An explicit native row stride overrides GL_PACK_ROW_LENGTH.
    const bool has_row_bytes = IsExtensionSupported(context, "GL_APPLE_row_bytes");
    GLint row_bytes = 0;
    if (has_row_bytes)
    {
        glGetIntegerv(GL_PACK_ROW_BYTES_APPLE, &row_bytes);
        glPixelStorei(GL_PACK_ROW_BYTES_APPLE, 16);
    }

#endif

    GLenum reverse_rows = 0;
    if (IsExtensionSupported(context, "GL_MESA_pack_invert"))
    {
        reverse_rows = GL_PACK_INVERT_MESA;
    }
    else if (IsExtensionSupported(context, "GL_ANGLE_pack_reverse_row_order"))
    {
        reverse_rows = GL_PACK_REVERSE_ROW_ORDER_ANGLE;
    }

    GLint previous_order = 0;
    if (reverse_rows)
    {
        glGetIntegerv(reverse_rows, &previous_order);
        glPixelStorei(reverse_rows, GL_TRUE);
    }

    // Leave room for padding and skips even if the driver applies the caller's layout.
    uint8_t bytes[64];
    memset(bytes, 0xa5, sizeof(bytes));
    ReadbackParams region = { 0, 0, 1, 2 };
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 29, 61, 89, 255, 1.0f, 0);
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 1, 1, 1);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 7, 17, 47, 255, 1.0f, 0);
    DisableState(context, STATE_SCISSOR_TEST);
    const uint8_t expected[] = { 47, 17, 7, 255, 89, 61, 29, 255 };
    bool valid = GetRenderTargetPixels(context, target, region, bytes, sizeof(expected)) == READBACK_RESULT_OK;
    valid &= memcmp(bytes, expected, sizeof(expected)) == 0;
    for (uint32_t i = sizeof(expected); i < sizeof(bytes); ++i)
    {
        valid &= bytes[i] == 0xa5;
    }

    if (reverse_rows)
    {
        GLint restored = 0;
        glGetIntegerv(reverse_rows, &restored);
        valid &= restored == GL_TRUE;
        glPixelStorei(reverse_rows, previous_order);
    }

#if defined(DM_PLATFORM_MACOS)
    if (has_row_bytes)
    {
        GLint restored = 0;
        glGetIntegerv(GL_PACK_ROW_BYTES_APPLE, &restored);
        valid &= restored == 16;
        glPixelStorei(GL_PACK_ROW_BYTES_APPLE, row_bytes);
    }

#endif

    for (uint32_t i = 0; i < count; ++i)
    {
        GLint value = 0;
        glGetIntegerv(names[i], &value);
        valid &= value == values[i];
        glPixelStorei(names[i], previous[i]);
    }

    return valid;
}

// Native extensions can change the scissor test in either direction without
// updating the engine cache. Resolve all samples and preserve the native state.
static bool CheckNativeScissorResolve(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
{
    using namespace dmGraphics;
    ReadbackParams outside = { 1, 1, 1, 1 };
    uint8_t pixel[4] = {};
    DisableState(context, STATE_SCISSOR_TEST);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 21, 0, 0, 255, 1.0f, 0);
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 0, 1, 1);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1.0f, 0);

    glDisable(GL_SCISSOR_TEST);
    bool valid = GetRenderTargetPixels(context, target, outside, pixel, sizeof(pixel)) == READBACK_RESULT_OK &&
                 pixel[2] == 21 && !glIsEnabled(GL_SCISSOR_TEST);

    DisableState(context, STATE_SCISSOR_TEST);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 91, 0, 0, 255, 1.0f, 0);
    glEnable(GL_SCISSOR_TEST);
#if defined(GL_DOUBLEBUFFER)
    // A native extension can configure each viewport independently. Only scissor zero affects the blit.
    uint16_t major, minor;
    GetAdapterVersion(context, major, minor);
    const bool indexed = major > 4 || (major == 4 && minor >= 1) || IsExtensionSupported(context, "GL_ARB_viewport_array");
    PFNGLDISABLEIPROC disable_i = 0;
    PFNGLISENABLEDIPROC is_enabled_i = 0;
    if (indexed)
    {
        disable_i = (PFNGLDISABLEIPROC) dmPlatform::GetProcAddress(GetWindow(context), "glDisablei");
        is_enabled_i = (PFNGLISENABLEDIPROC) dmPlatform::GetProcAddress(GetWindow(context), "glIsEnabledi");
        if (!disable_i || !is_enabled_i)
        {
            glDisable(GL_SCISSOR_TEST);
            return false;
        }

        disable_i(GL_SCISSOR_TEST, 1);
    }

#endif
    valid &= GetRenderTargetPixels(context, target, outside, pixel, sizeof(pixel)) == READBACK_RESULT_OK &&
             pixel[2] == 91 && glIsEnabled(GL_SCISSOR_TEST);
#if defined(GL_DOUBLEBUFFER)
    if (indexed)
    {
        valid &= !is_enabled_i(GL_SCISSOR_TEST, 1);
        disable_i(GL_SCISSOR_TEST, 1);
        SetRenderTarget(context, 0, RenderTargetBindingParams());
        valid &= glIsEnabled(GL_SCISSOR_TEST) && !is_enabled_i(GL_SCISSOR_TEST, 1);
        SetRenderTarget(context, target, RenderTargetBindingParams());
    }

#endif
    glDisable(GL_SCISSOR_TEST);
    return valid;
}

// A scissored draw must not clip the MSAA resolve or lose the scissor state,
// whether readback or a target switch triggers the resolve.
static bool CheckScissoredResolve(dmGraphics::HContext context, dmGraphics::HRenderTarget target, bool unbind)
{
    using namespace dmGraphics;
    const uint8_t red = unbind ? 97 : 41;
    Clear(context, BUFFER_TYPE_COLOR0_BIT, red, 0, 0, 255, 1.0f, 0);
    EnableState(context, STATE_SCISSOR_TEST);
    SetScissor(context, 0, 0, 1, 1);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 0, 255, 0, 255, 1.0f, 0);
    if (unbind)
    {
        SetRenderTarget(context, 0, RenderTargetBindingParams());
    }

    ReadbackParams outside = { 1, 1, 1, 1 };
    uint8_t pixel[4];
    const bool valid = GetRenderTargetPixels(context, target, outside, pixel, sizeof(pixel)) == READBACK_RESULT_OK &&
                       pixel[2] == red && glIsEnabled(GL_SCISSOR_TEST);
    DisableState(context, STATE_SCISSOR_TEST);
    return valid;
}

#endif

// Discarded window and offscreen colors stay unreadable across empty rebinds
// until each receives a new stored color write.
static bool CheckDiscardedColorReadback(dmGraphics::HContext context, dmGraphics::HRenderTarget target)
{
    using namespace dmGraphics;
    RenderTargetBindingParams transient = {};
    transient.m_TransientBufferTypes = BUFFER_TYPE_COLOR0_BIT;
    ReadbackParams sample = { 0, 0, 1, 1 };
    uint8_t pixel[4] = { 0xa5, 0xa5, 0xa5, 0xa5 };
    bool valid = true;
    SetRenderTarget(context, target, transient);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 16, 0, 0, 255, 1.0f, 0);
    valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    SetRenderTarget(context, 0, transient);
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 32, 0, 0, 255, 1.0f, 0);
    valid &= GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    SetRenderTarget(context, target, RenderTargetBindingParams());
    valid &= GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    SetRenderTarget(context, 0, RenderTargetBindingParams());
    valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    valid &= GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    valid &= pixel[2] == 0xa5;

#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL) && defined(GL_DOUBLEBUFFER)
    if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
    {
        // A front-only clear cannot restore the window's discarded back buffer.
        GLint previous = 0;
        glGetIntegerv(GL_DRAW_BUFFER, &previous);
        glDrawBuffer(GL_FRONT);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 48, 0, 0, 255, 1.0f, 0);
        glDrawBuffer(previous);
        valid &= GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
    }

#endif
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 64, 0, 0, 255, 1.0f, 0);
    if (IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK))
    {
        valid &= GetRenderTargetPixels(context, 0, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK && pixel[2] == 64;
    }

    SetRenderTarget(context, target, RenderTargetBindingParams());
    valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
    if (GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
    {
        // Empty and fully clipped scissors leave the discarded color untouched.
        uint32_t width, height;
        GetRenderTargetSize(context, target, BUFFER_TYPE_COLOR0_BIT, width, height);
        const int32_t boxes[][4] = {
            { 0, 0, 0, 1 },
            { (int32_t) width, 0, 1, 1 },
            { 0, (int32_t) height, 1, 1 },
            { -1, 0, 1, 1 },
            { 0, -1, 1, 1 }
        };
        EnableState(context, STATE_SCISSOR_TEST);
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(boxes); ++i)
        {
            SetScissor(context, boxes[i][0], boxes[i][1], boxes[i][2], boxes[i][3]);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 96, 0, 0, 255, 1.0f, 0);
            valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
        }

        DisableState(context, STATE_SCISSOR_TEST);

#if defined(GL_DOUBLEBUFFER)
        // glDrawBuffer changes every output, so only use it on the single-attachment target.
        if (!GetRenderTargetTexture(context, target, BUFFER_TYPE_COLOR1_BIT))
        {
            GLint previous = 0;
            glGetIntegerv(GL_DRAW_BUFFER, &previous);
            glDrawBuffer(GL_NONE);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 96, 0, 0, 255, 1.0f, 0);
            valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
            glDrawBuffer(previous);
        }

#endif

        // A native extension can mask every channel outside the engine cache.
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 112, 0, 0, 255, 1.0f, 0);
        valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_UNSUPPORTED;
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

        // A negative origin can still cover the first pixel.
        EnableState(context, STATE_SCISSOR_TEST);
        SetScissor(context, -1, -1, 2, 2);
        Clear(context, BUFFER_TYPE_COLOR0_BIT, 120, 0, 0, 255, 1.0f, 0);
        valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK && pixel[2] == 120;
        DisableState(context, STATE_SCISSOR_TEST);
    }

#endif
    Clear(context, BUFFER_TYPE_COLOR0_BIT, 128, 0, 0, 255, 1.0f, 0);
    valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK && pixel[2] == 128;
    return valid;
}

// Verifies target selection, MSAA resolve, cube faces, BGRA packing and invalid
// regions. The capture harness supplies an MRT draw; DX12 uses per-attachment clears.
// The caller owns an active frame and supplies a target to restore afterwards.
static bool CheckReadPixelsTargets(dmGraphics::HContext context, dmGraphics::HRenderTarget restore_target,
    void (*draw_mrt)(dmGraphics::HContext, uint32_t, void*), void* user_data)
{
    using namespace dmGraphics;
    const uint32_t size = 16;
    const bool can_read_window = IsContextFeatureSupported(context, CONTEXT_FEATURE_BACKBUFFER_READBACK);
    const ReadbackResult window_result = can_read_window ? READBACK_RESULT_OK : READBACK_RESULT_UNSUPPORTED;
    bool valid = true;
    DisableState(context, STATE_SCISSOR_TEST);
    SetColorMask(context, true, true, true, true);
    for (uint32_t kind = 0; kind < 3; ++kind)
    {
        RenderTargetCreationParams params;
        params.m_SampleCount = kind == 1 ? 4 : 1;
        params.m_TextureType = kind == 2 ? TEXTURE_TYPE_CUBE_MAP : TEXTURE_TYPE_2D;
        params.m_ColorBufferCreationParams[0].m_Width = size;
        params.m_ColorBufferCreationParams[0].m_Height = size;
        params.m_ColorBufferParams[0].m_Width = size;
        params.m_ColorBufferParams[0].m_Height = size;
        params.m_ColorBufferParams[0].m_Format = TEXTURE_FORMAT_RGBA;
        params.m_ColorBufferLoadOps[0] = ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[0] = ATTACHMENT_OP_STORE;
        params.m_ColorBufferCreationParams[1] = params.m_ColorBufferCreationParams[0];
        params.m_ColorBufferParams[1] = params.m_ColorBufferParams[0];
        params.m_ColorBufferLoadOps[1] = ATTACHMENT_OP_LOAD;
        params.m_ColorBufferStoreOps[1] = ATTACHMENT_OP_STORE;
        if (kind == 0 && GetInstalledAdapterFamily() == ADAPTER_FAMILY_VULKAN)
        {
            // Vulkan packs a COLOR1-only target into slot zero. It still has no readable COLOR0.
            HRenderTarget color1 = NewRenderTarget(context, BUFFER_TYPE_COLOR1_BIT, params);
            if (!color1)
            {
                return false;
            }

            valid &= ValidateReadbackSource(context, color1, false) == READBACK_RESULT_UNSUPPORTED;
            DeleteRenderTarget(context, color1);
        }

        const uint32_t buffers = BUFFER_TYPE_COLOR0_BIT | (kind == 1 ? BUFFER_TYPE_COLOR1_BIT : 0);
        HRenderTarget target = NewRenderTarget(context, buffers, params);
        if (!target) return false;
        const uint32_t faces = kind == 2 ? 6 : 1;
        // Populate every face before reading, to distinguish the selected face
        // from face zero even when readback interrupts and resumes a render pass.
        for (uint32_t face = 0; face < faces; ++face)
        {
            RenderTargetBindingParams binding = {};
            binding.m_CubeMapFace = (CubeMapFace) face;
            SetRenderTarget(context, target, binding);
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 31 + face * 23, 73, 149, 255, 1.0f, 0);
            if (kind == 1)
            {
                if (draw_mrt)
                {
                    draw_mrt(context, size, user_data);
                }
                else
                {
                    Clear(context, BUFFER_TYPE_COLOR1_BIT, 0, 255, 0, 255, 1.0f, 0);
                }

                // Explicit readback resolves the bound MRT before any target switch.
                // Resolving the green COLOR1 must not overwrite COLOR0.
                const ReadbackParams sample = { 0, 0, 1, 1 };
                uint8_t pixel[4] = {};
                valid &= GetRenderTargetPixels(context, target, sample, pixel, sizeof(pixel)) == READBACK_RESULT_OK;
                valid &= pixel[0] == 149 && pixel[1] == 73 && pixel[2] == 31 && pixel[3] == 255;
            }
        }
        for (uint32_t face = 0; face < faces; ++face)
        {
            RenderTargetBindingParams binding = {};
            binding.m_CubeMapFace = (CubeMapFace) face;
            SetRenderTarget(context, target, binding);
            uint8_t pixels[size * size * 4];
            memset(pixels, 0, sizeof(pixels));
            ReadPixels(context, 0, 0, size, size, pixels, sizeof(pixels));
            for (uint32_t i = 0; i < sizeof(pixels); i += 4)
                valid &= pixels[i] == 149 && pixels[i + 1] == 73 && pixels[i + 2] == 31 + face * 23 && pixels[i + 3] == 255;
            // A second clear and read must include the new work after resuming.
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 197, 59, 11, 255, 1.0f, 0);
            ReadPixels(context, 1, 2, 1, 1, pixels, sizeof(pixels));
            valid &= pixels[0] == 11 && pixels[1] == 59 && pixels[2] == 197 && pixels[3] == 255;
        }
        uint8_t pixels[size * size * 4];
        memset(pixels, 0xa5, sizeof(pixels));
        if (kind < 2)
        {
            // A clear after reading an unbound target must still draw to the bound target.
            ReadbackParams sample = { 0, 0, 1, 1 };
            SetRenderTarget(context, 0, RenderTargetBindingParams());
#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
            if (kind == 0 && GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
            {
                // Leave an unrelated GL_INVALID_ENUM pending before the valid read.
                glEnable(0);
            }

#endif
            valid &= GetRenderTargetPixels(context, target, sample, pixels, sizeof(pixels)) == READBACK_RESULT_OK;
            valid &= pixels[0] == 11 && pixels[1] == 59 && pixels[2] == 197;
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 23, 67, 137, 255, 1.0f, 0);
            SetRenderTarget(context, target, RenderTargetBindingParams());
            valid &= GetRenderTargetPixels(context, 0, sample, pixels, sizeof(pixels)) == window_result;
            if (can_read_window)
            {
                valid &= pixels[0] == 137 && pixels[1] == 67 && pixels[2] == 23;
            }

            ReadPixels(context, 0, 0, 1, 1, pixels, sizeof(pixels));
            valid &= pixels[0] == 11 && pixels[1] == 59 && pixels[2] == 197;
            Clear(context, BUFFER_TYPE_COLOR0_BIT, 51, 81, 91, 255, 1.0f, 0);
            valid &= GetRenderTargetPixels(context, 0, sample, pixels, sizeof(pixels)) == window_result;
            if (can_read_window)
            {
                valid &= pixels[0] == 137 && pixels[1] == 67 && pixels[2] == 23;
            }

            ReadPixels(context, 0, 0, 1, 1, pixels, sizeof(pixels));
            valid &= pixels[0] == 91 && pixels[1] == 81 && pixels[2] == 51;
#if defined(DM_TEST_APP_GRAPHICS_HAS_OPENGL)
            if (kind == 0 && GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
            {
                valid &= CheckPixelPackState(context, target);
#if defined(GL_DOUBLEBUFFER)
                valid &= CheckWindowReadBuffer(context, target);
                valid &= CheckNativeDrawFramebuffer(context, target, restore_target);
                valid &= CheckMixedAttachmentSizes(context, target, params);
                valid &= CheckRemappedColorMask(context, target);
#endif
            }
            if (kind == 1 && GetInstalledAdapterFamily() == ADAPTER_FAMILY_OPENGL)
            {
                valid &= CheckNativeScissorResolve(context, target);
                valid &= CheckScissoredResolve(context, target, false);
                valid &= CheckScissoredResolve(context, target, true);
            }

#endif
            valid &= CheckDiscardedColorReadback(context, target);
            memset(pixels, 0xa5, sizeof(pixels));
        }
        // Expected validation errors must not fail the image runner. Common
        // argument validation only needs one target; bounds vary by adapter.
        const LogSeverity log_level = dmLogGetLevel();
        dmLogSetLevel(LOG_SEVERITY_FATAL);
        if (kind == 0)
        {
            ReadPixels(context, -1, 0, 1, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, -1, 1, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, size, size, pixels, 1);
            ReadPixels(context, 0, 0, 0, 1, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, 1, 0, pixels, sizeof(pixels));
            ReadPixels(context, 0, 0, 1, 1, 0, sizeof(pixels));
            ReadPixels(context, 0, 0, 0xffffffffu, 0xffffffffu, pixels, sizeof(pixels));
        }
        ReadPixels(context, size, 0, 1, 1, pixels, sizeof(pixels));
        ReadPixels(context, 0, size, 1, 1, pixels, sizeof(pixels));
        dmLogSetLevel(log_level);
        for (uint32_t i = 0; i < sizeof(pixels); ++i) valid &= pixels[i] == 0xa5;
        SetRenderTarget(context, restore_target, RenderTargetBindingParams());
        DeleteRenderTarget(context, target);
        ReadbackParams sample = { 0, 0, 1, 1 };
        valid &= GetRenderTargetPixels(context, target, sample, pixels, sizeof(pixels)) == READBACK_RESULT_INVALID_ARGUMENT;
        valid &= GetRenderTargetPixels(context, ~(HRenderTarget)0, sample, pixels, sizeof(pixels)) == READBACK_RESULT_INVALID_ARGUMENT;
        valid &= pixels[0] == 0xa5;
        if (!valid)
        {
            dmLogError("ReadPixels target checks failed for kind %u (2D=0, MSAA=1, cube=2)", kind);
            return false;
        }
    }
    return valid;
}

#endif
