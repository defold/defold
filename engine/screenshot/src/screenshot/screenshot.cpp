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

#include "screenshot.h"
#include "fpng.h"

#include <dlib/array.h>
#include <dlib/atomic.h>
#include <dlib/crypt.h>
#include <dlib/dstrings.h>
#include <dlib/math.h>
#include <dlib/memprofile.h>
#include <dlib/static_assert.h>
#include <dlib/sys.h>
#include <dlib/thread.h>
#include <dlib/time.h>
#include <graphics/graphics.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Screenshots can be enabled when the app manifest excludes image.
#define STB_IMAGE_RESIZE_STATIC
#define STBIRDEF static inline
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb/stb_image_resize.h>

namespace dmScreenshot
{
    struct CaptureJob
    {
        CaptureParams    m_Params;
        CaptureResult    m_Capture;
        uint32_t         m_AcceptedFrame;
        uint8_t*         m_ResizeSource;
        uint32_t         m_SourceWidth;
        uint32_t         m_SourceHeight;
        char             m_Path[MAX_PATH_SIZE];
        FComplete        m_Complete;
        void*            m_Context;
        dmThread::Thread m_Worker;
        int32_atomic_t   m_Done;
        bool             m_SwapRedBlue;
    };

    static const uint32_t MAX_RESIZE_DIMENSION = 16384;
    static CaptureJob*    g_Job;

    static dmGraphics::HContext GetGraphicsContext()
    {
        return dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_NONE ? 0 : dmGraphics::GetInstalledContext();
    }

    bool IsBackbufferReadbackSupported()
    {
        dmGraphics::HContext context = GetGraphicsContext();
        return context && dmGraphics::IsContextFeatureSupported(context, dmGraphics::CONTEXT_FEATURE_BACKBUFFER_READBACK);
    }

    struct CaptureSource
    {
        dmGraphics::HTexture       m_Texture;
        dmGraphics::TextureInfo    m_Info;
        dmGraphics::ReadbackParams m_Region;
        uint32_t                   m_Size;
    };

    static Result GetCaptureSource(dmGraphics::HContext context, dmGraphics::HRenderTarget target, CaptureSource& source)
    {
        if (!context)
        {
            return RESULT_UNSUPPORTED;
        }

        if (target && (target > dmGraphics::MAX_ASSET_HANDLE_VALUE || dmGraphics::GetAssetType(target) != dmGraphics::ASSET_TYPE_RENDER_TARGET))
        {
            return RESULT_INVALID_TARGET;
        }

        if (target == dmGraphics::DM_RENDER_TARGET_BACKBUFFER && !dmGraphics::IsContextFeatureSupported(context, dmGraphics::CONTEXT_FEATURE_BACKBUFFER_READBACK))
        {
            return RESULT_UNSUPPORTED;
        }

        source.m_Region.m_Origin = dmGraphics::READBACK_ORIGIN_TOP_LEFT;
        if (dmGraphics::GetRenderTargetTexture(context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, &source.m_Texture, &source.m_Region.m_CubeMapFace) != dmGraphics::RESULT_OK ||
            dmGraphics::GetTextureInfo(context, source.m_Texture, &source.m_Info) != dmGraphics::RESULT_OK)
        {
            // A live target without COLOR0 is unsupported. A deleted target is invalid.
            return target && !dmGraphics::IsAssetHandleValid(context, target) ? RESULT_INVALID_TARGET : RESULT_UNSUPPORTED;
        }

        const dmGraphics::TextureInfo& info = source.m_Info;
        if (info.m_Type != dmGraphics::TEXTURE_TYPE_2D ||
            (info.m_Format != dmGraphics::TEXTURE_FORMAT_RGBA && info.m_Format != dmGraphics::TEXTURE_FORMAT_BGRA8U))
        {
            return RESULT_UNSUPPORTED;
        }

        source.m_Size = dmGraphics::GetTextureReadbackSize(info, source.m_Region);
        return source.m_Size ? RESULT_OK : RESULT_UNSUPPORTED;
    }

    const char* GetResultString(Result result)
    {
        static const char* const messages[] = {
            "OK",
            "A screenshot is already pending",
            "The selected source does not support screenshot readback",
            "Invalid screenshot options",
            "Invalid or deleted screenshot render target",
            "The requested screenshot frame has already passed",
            "The requested frame finished without a screenshot readback",
            "Failed to read the screenshot pixels",
            "Cannot resize screenshots with a source width or height above 16384 pixels",
            "Failed to encode the PNG",
            "Failed to write the screenshot file",
            "Insufficient resources for screenshot capture",
        };
        DM_STATIC_ASSERT(DM_ARRAY_SIZE(messages) == RESULT_COUNT, ScreenshotResultMessageCount);

        const uint32_t index = (uint32_t)result;
        return index < RESULT_COUNT ? messages[index] : "Unknown screenshot error";
    }

    Result Capture(const CaptureParams& params, FComplete complete, void* context)
    {
        if ((params.m_Output == OUTPUT_PNG_FILE) != (params.m_Path != 0) ||
            (params.m_Path && (!params.m_Path[0] || strlen(params.m_Path) >= MAX_PATH_SIZE)) ||
            params.m_AfterFrames > MAX_AFTER_FRAMES || (params.m_Frame && params.m_AfterFrames) ||
            !IsValidResolutionMultiplier(params.m_ResolutionMultiplier) || !complete)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        const uint32_t completed_frame = GetCompletedFrameCount();
        if (params.m_Frame && params.m_Frame <= completed_frame)
        {
            return RESULT_FRAME_PASSED;
        }

        if (g_Job)
        {
            return RESULT_BUSY;
        }

        CaptureSource source;
        Result result = GetCaptureSource(GetGraphicsContext(), params.m_RenderTarget, source);
        if (result != RESULT_OK)
        {
            return result;
        }

        DM_MEMORY_SCOPE("Extension/Screenshot");
        CaptureJob* job = new CaptureJob();
        job->m_Params = params;
        job->m_AcceptedFrame = completed_frame;
        if (params.m_Path)
        {
            dmStrlCpy(job->m_Path, params.m_Path, sizeof(job->m_Path));
            job->m_Params.m_Path = job->m_Path;
            job->m_Capture.m_Path = job->m_Path;
        }

        job->m_Complete = complete;
        job->m_Context = context;
        g_Job = job;
        return RESULT_OK;
    }

    static bool WriteFile(const char* path, const void* data, size_t size)
    {
        char temporary[MAX_PATH_SIZE + 40];
        dmSnPrintf(temporary, sizeof(temporary), "%s.%llx.tmp", path, (unsigned long long)dmTime::GetMonotonicTime());
        // Exclusive creation preserves another process's file even on a name collision.
        FILE* file = fopen(temporary, "wbx");
        if (!file)
        {
            return false;
        }

        bool written = fwrite(data, 1, size, file) == size;
        bool closed = fclose(file) == 0;
        if (written && closed && dmSys::Rename(path, temporary) == dmSys::RESULT_OK)
        {
            return true;
        }

        remove(temporary);
        return false;
    }

#if defined(DM_SCREENSHOT_TEST)
    void* AllocatePngBuffer(size_t size);
#else
    static void* AllocatePngBuffer(size_t size)
    {
        return malloc(size);
    }

#endif

    static void ProcessPixels(void* arg)
    {
        DM_MEMORY_SCOPE("Extension/Screenshot");
        CaptureJob* job = (CaptureJob*)arg;
        CaptureResult& capture = job->m_Capture;
        if (job->m_ResizeSource)
        {
            // Filter the four channels independently before converting the smaller image to RGBA.
            int resized = stbir_resize_uint8(job->m_ResizeSource, job->m_SourceWidth, job->m_SourceHeight, 0,
                                             capture.m_Bytes, capture.m_Width, capture.m_Height, 0, 4);
            free(job->m_ResizeSource);
            job->m_ResizeSource = 0;
            if (!resized)
            {
                capture.m_Result = RESULT_OUT_OF_MEMORY;
                dmAtomicStoreRelease32(&job->m_Done, 1);
                return;
            }
        }

        if (job->m_SwapRedBlue)
        {
            uint8_t* pixel = capture.m_Bytes;
            for (uint32_t i = 0; i < capture.m_Width * capture.m_Height; ++i, pixel += 4)
            {
                uint8_t temp = pixel[0];
                pixel[0] = pixel[2];
                pixel[2] = temp;
            }
        }

        const uint8_t* data = capture.m_Bytes;
        uint8_t* png = 0;
        if (capture.m_Path)
        {
            // Reserve the stored-block fallback and a single filter row before encoding.
            const uint32_t capacity = dmScreenshotFpng::fpng_get_buffer_size(capture.m_Width, capture.m_Height);
            png = capacity ? (uint8_t*)AllocatePngBuffer(capacity) : 0;
            if (!png)
            {
                capture.m_Result = RESULT_OUT_OF_MEMORY;
            }
            else
            {
                dmScreenshotFpng::fpng_init();
                capture.m_Size = dmScreenshotFpng::fpng_encode_image_to_memory(data, capture.m_Width, capture.m_Height, png, capacity);
                if (!capture.m_Size)
                {
                    capture.m_Result = RESULT_ENCODE_FAILED;
                }
                else if (!WriteFile(capture.m_Path, png, capture.m_Size))
                {
                    capture.m_Result = RESULT_WRITE_FAILED;
                }

                data = png;
            }
        }

        if (job->m_Params.m_ComputeHash && capture.m_Result == RESULT_OK)
        {
            uint8_t digest[32];
            dmCrypt::HashSha256(data, capture.m_Size, digest);
            for (uint32_t i = 0; i < sizeof(digest); ++i)
            {
                dmSnPrintf(capture.m_Sha256 + i * 2, 3, "%02x", digest[i]);
            }
        }

        free(png);
        dmAtomicStoreRelease32(&job->m_Done, 1);
    }

    static Result StartReadback(CaptureJob* job)
    {
        // A delayed request must use the attachment, dimensions and channel order of the capture frame.
        dmGraphics::HContext context = GetGraphicsContext();
        CaptureSource source;
        Result result = GetCaptureSource(context, job->m_Params.m_RenderTarget, source);
        if (result != RESULT_OK)
        {
            return result;
        }

        CaptureResult& capture = job->m_Capture;
        job->m_SourceWidth = source.m_Info.m_Width;
        job->m_SourceHeight = source.m_Info.m_Height;
        job->m_SwapRedBlue = source.m_Info.m_Format == dmGraphics::TEXTURE_FORMAT_BGRA8U;

        // Bound the readback, encoder scratch space and fpng's 32-bit size arithmetic.
        if (source.m_Size > 8192u * 8192u * 4u)
        {
            return RESULT_READBACK_FAILED;
        }

        const double multiplier = job->m_Params.m_ResolutionMultiplier;
        capture.m_Width = dmMath::Max(1u, (uint32_t)nearbyint(job->m_SourceWidth * multiplier));
        capture.m_Height = dmMath::Max(1u, (uint32_t)nearbyint(job->m_SourceHeight * multiplier));
        const bool resize = job->m_SourceWidth != capture.m_Width || job->m_SourceHeight != capture.m_Height;
        if (resize && (job->m_SourceWidth > MAX_RESIZE_DIMENSION || job->m_SourceHeight > MAX_RESIZE_DIMENSION))
        {
            return RESULT_RESIZE_LIMIT;
        }

        const uint32_t pixels = capture.m_Width * capture.m_Height;
        capture.m_Size = pixels * 4;
        if (job->m_Params.m_Output != OUTPUT_RGBA_BUFFER)
        {
            capture.m_Bytes = (uint8_t*)malloc(capture.m_Size);
            if (!capture.m_Bytes)
            {
                return RESULT_OUT_OF_MEMORY;
            }
        }
        else
        {
            dmBuffer::StreamDeclaration stream = { dmHashString64("data"), dmBuffer::VALUE_TYPE_UINT8, 4 };
            if (dmBuffer::Create(pixels, &stream, 1, &capture.m_Buffer) != dmBuffer::RESULT_OK)
            {
                return RESULT_OUT_OF_MEMORY;
            }

            dmBuffer::GetBytes(capture.m_Buffer, (void**)&capture.m_Bytes, &capture.m_Size);
        }

        // Full-size captures read directly into the output storage, including Lua buffers.
        uint8_t* readback = capture.m_Bytes;
        if (resize)
        {
            job->m_ResizeSource = (uint8_t*)malloc(source.m_Size);
            if (!job->m_ResizeSource)
            {
                return RESULT_OUT_OF_MEMORY;
            }

            readback = job->m_ResizeSource;
        }

        dmGraphics::Result read = dmGraphics::ReadTexture(context, source.m_Texture, source.m_Region, readback, source.m_Size);
        if (read != dmGraphics::RESULT_OK)
        {
            return read == dmGraphics::RESULT_NOT_SUPPORTED ? RESULT_UNSUPPORTED : RESULT_READBACK_FAILED;
        }

        job->m_Worker = dmThread::New(ProcessPixels, 512 * 1024, job, "screenshot");
        return job->m_Worker ? RESULT_OK : RESULT_OUT_OF_MEMORY;
    }

    void PostRender()
    {
        CaptureJob* job = g_Job;
        if (!job || job->m_Worker || dmAtomicLoadAcquire32(&job->m_Done))
        {
            return;
        }

        if (job->m_Params.m_AfterFrames)
        {
            --job->m_Params.m_AfterFrames;
            return;
        }

        // The engine increments its completed frame count after this frame's Flip.
        const uint32_t frame = GetCompletedFrameCount() + 1;
        if (job->m_Params.m_Frame && job->m_Params.m_Frame != frame)
        {
            return;
        }

        job->m_Capture.m_EngineFrame = frame;
        Result result = StartReadback(job);
        if (result != RESULT_OK)
        {
            job->m_Capture.m_Result = result;
            dmAtomicStoreRelease32(&job->m_Done, 1);
        }
    }

    static void FinishCapture(bool notify)
    {
        CaptureJob* job = g_Job;
        g_Job = 0;
        if (job->m_Worker)
        {
            dmThread::Join(job->m_Worker);
#if defined(_WIN32)
            dmThread::Detach(job->m_Worker);
#endif
        }

        CaptureResult& capture = job->m_Capture;
        if (job->m_Params.m_Output == OUTPUT_PNG_FILE)
        {
            free(capture.m_Bytes);
            capture.m_Bytes = 0;
        }
        else if (job->m_Params.m_Output == OUTPUT_RGBA_BUFFER)
        {
            capture.m_Bytes = 0; // The pixel storage belongs to m_Buffer.
        }

        if (notify)
        {
            job->m_Complete(job->m_Context, capture);
        }

        if (capture.m_Buffer)
        {
            dmBuffer::Destroy(capture.m_Buffer);
        }

        free(job->m_ResizeSource);
        free(capture.m_Bytes);
        delete job;
    }

    bool CancelPendingCapture(Output output, void* context)
    {
        if (!g_Job || g_Job->m_Params.m_Output != output || g_Job->m_Context != context ||
            g_Job->m_Worker || dmAtomicLoadAcquire32(&g_Job->m_Done))
        {
            return false;
        }

        FinishCapture(false);
        return true;
    }

    void Update(FComplete owner)
    {
        CaptureJob* job = g_Job;
        if (!job || (owner && job->m_Complete != owner))
        {
            return;
        }

        if (dmAtomicLoadAcquire32(&job->m_Done))
        {
            FinishCapture(true);
            return;
        }

        if (job->m_Worker)
        {
            return;
        }

        // The engine advances even when rendering is skipped. Never substitute a later frame.
        const uint32_t completed_frame = GetCompletedFrameCount();
        const uint32_t frame = job->m_Params.m_Frame;
        if (frame && (completed_frame >= frame || completed_frame < job->m_AcceptedFrame))
        {
            job->m_Capture.m_EngineFrame = frame;
            job->m_Capture.m_Result = RESULT_FRAME_MISSED;
            FinishCapture(true);
            return;
        }

        // A deleted handle cannot become valid again while we wait for the requested frame.
        if (job->m_Params.m_RenderTarget)
        {
            dmGraphics::HContext context = GetGraphicsContext();
            if (!context || !dmGraphics::IsAssetHandleValid(context, job->m_Params.m_RenderTarget))
            {
                job->m_Capture.m_EngineFrame = frame ? frame : completed_frame;
                job->m_Capture.m_Result = RESULT_INVALID_TARGET;
                FinishCapture(true);
            }
        }
    }

    void Finalize()
    {
        if (g_Job)
        {
            FinishCapture(false);
        }
    }

}
