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

#include <dlib/atomic.h>
#include <dlib/crypt.h>
#include <dlib/dstrings.h>
#include <dlib/sys.h>
#include <dlib/thread.h>
#include <dlib/time.h>
#include <graphics/graphics.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace dmScreenshot
{
    struct CaptureJob
    {
        CaptureParams    m_Params;
        CaptureResult    m_Capture;
        char             m_Path[MAX_PATH_SIZE];
        FComplete        m_Complete;
        void*            m_Context;
        dmThread::Thread m_Worker;
        int32_atomic_t   m_Done;
        bool             m_FlipRows;
    };

    static CaptureJob* g_Job;

    static dmGraphics::HContext GetGraphicsContext()
    {
        return dmGraphics::GetInstalledAdapterFamily() == dmGraphics::ADAPTER_FAMILY_NONE ? 0 : dmGraphics::GetInstalledContext();
    }

    bool IsBackbufferSupported()
    {
        dmGraphics::HContext context = GetGraphicsContext();
        return context && dmGraphics::IsContextFeatureSupported(context, dmGraphics::CONTEXT_FEATURE_BACKBUFFER_READBACK);
    }

    static Result CheckSource(dmGraphics::HRenderTarget target, bool check_transient)
    {
        if (!target)
        {
            return IsBackbufferSupported() ? RESULT_OK : RESULT_UNSUPPORTED;
        }

        dmGraphics::HContext context = GetGraphicsContext();
        dmGraphics::ReadPixelsResult result = dmGraphics::ValidateReadPixelsSource(context, target, check_transient);
        if (result == dmGraphics::READ_PIXELS_RESULT_INVALID_ARGUMENT)
        {
            return RESULT_INVALID_TARGET;
        }

        if (result != dmGraphics::READ_PIXELS_RESULT_OK || dmGraphics::GetRenderTargetTextureType(context, target) != dmGraphics::TEXTURE_TYPE_2D)
        {
            return RESULT_UNSUPPORTED;
        }

        return RESULT_OK;
    }

    const char* ResultString(Result result)
    {
        switch (result)
        {
            case RESULT_OK:
            {
                return "OK";
            }
            case RESULT_BUSY:
            {
                return "A screenshot is already pending";
            }
            case RESULT_UNSUPPORTED:
            {
                return "The selected source does not support screenshot readback";
            }
            case RESULT_INVALID_ARGUMENT:
            {
                return "Invalid screenshot options";
            }
            case RESULT_INVALID_TARGET:
            {
                return "Invalid or deleted screenshot render target";
            }
            case RESULT_READBACK_FAILED:
            {
                return "Failed to read the screenshot pixels";
            }
            case RESULT_ENCODE_FAILED:
            {
                return "Failed to encode the PNG";
            }
            case RESULT_WRITE_FAILED:
            {
                return "Failed to write the screenshot file";
            }
            case RESULT_OUT_OF_MEMORY:
            {
                return "Insufficient resources for screenshot capture";
            }
        }

        return "Unknown screenshot error";
    }

    Result Capture(const CaptureParams& params, FComplete complete, void* context)
    {
        if ((params.m_Output == OUTPUT_PNG_FILE) != (params.m_Path != 0) ||
            (params.m_Path && (!params.m_Path[0] || strlen(params.m_Path) >= MAX_PATH_SIZE)) || params.m_AfterFrames > MAX_AFTER_FRAMES || !complete)
        {
            return RESULT_INVALID_ARGUMENT;
        }

        if (g_Job)
        {
            return RESULT_BUSY;
        }

        Result result = CheckSource(params.m_RenderTarget, false);
        if (result != RESULT_OK)
        {
            return result;
        }

        CaptureJob* job = new CaptureJob();
        job->m_Params = params;
        job->m_FlipRows = params.m_RenderTarget && dmGraphics::IsRenderTargetReadbackFlipped();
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

    static void ProcessPixels(void* arg)
    {
        CaptureJob* job = (CaptureJob*)arg;
        CaptureResult& capture = job->m_Capture;
        if (job->m_FlipRows)
        {
            dmGraphics::FlipPixelsVertically(capture.m_Bytes, capture.m_Width, capture.m_Height);
        }

        dmGraphics::SwizzleRGBAToBGRA(capture.m_Bytes, capture.m_Width * capture.m_Height);
        const uint8_t* data = capture.m_Bytes;
        std::vector<uint8_t> png;
        if (capture.m_Path)
        {
            dmScreenshotFpng::fpng_init();
            if (!dmScreenshotFpng::fpng_encode_image_to_memory(data, capture.m_Width, capture.m_Height, 4, png))
            {
                capture.m_Result = RESULT_ENCODE_FAILED;
            }
            else if (!WriteFile(capture.m_Path, png.data(), png.size()))
            {
                capture.m_Result = RESULT_WRITE_FAILED;
            }
            else
            {
                data = png.data();
                capture.m_Size = (uint32_t)png.size();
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

        dmAtomicStoreRelease32(&job->m_Done, 1);
    }

    static Result StartReadback(CaptureJob* job)
    {
        dmGraphics::HRenderTarget target = job->m_Params.m_RenderTarget;
        Result result = CheckSource(target, true);
        if (result != RESULT_OK)
        {
            return result;
        }

        dmGraphics::HContext context = GetGraphicsContext();
        CaptureResult& capture = job->m_Capture;
        if (target)
        {
            dmGraphics::GetRenderTargetSize(context, target, dmGraphics::BUFFER_TYPE_COLOR0_BIT, capture.m_Width, capture.m_Height);
        }
        else
        {
            capture.m_Width = dmGraphics::GetWindowWidth(context);
            capture.m_Height = dmGraphics::GetWindowHeight(context);
        }

        // Bound the readback, encoder scratch space and fpng's 32-bit size arithmetic.
        uint64_t pixels = (uint64_t)capture.m_Width * capture.m_Height;
        if (!pixels || pixels > 8192u * 8192u || capture.m_Width > (1u << 24) || capture.m_Height > (1u << 24))
        {
            return RESULT_READBACK_FAILED;
        }

        uint32_t bytes = (uint32_t)pixels * 4;
        capture.m_Size = bytes;
        if (job->m_Params.m_Output != OUTPUT_RGBA_BUFFER)
        {
            capture.m_Bytes = (uint8_t*)malloc(bytes);
            if (!capture.m_Bytes)
            {
                return RESULT_OUT_OF_MEMORY;
            }
        }
        else
        {
            dmBuffer::StreamDeclaration stream = { dmHashString64("data"), dmBuffer::VALUE_TYPE_UINT8, 4 };
            if (dmBuffer::Create((uint32_t)pixels, &stream, 1, &capture.m_Buffer) != dmBuffer::RESULT_OK)
            {
                return RESULT_OUT_OF_MEMORY;
            }

            dmBuffer::GetBytes(capture.m_Buffer, (void**)&capture.m_Bytes, &capture.m_Size);
        }

        dmGraphics::ReadPixelsParams region = { 0, 0, capture.m_Width, capture.m_Height };
        dmGraphics::ReadPixelsResult read = dmGraphics::ReadPixels(context, target, region, capture.m_Bytes, bytes);
        if (read != dmGraphics::READ_PIXELS_RESULT_OK)
        {
            return read == dmGraphics::READ_PIXELS_RESULT_UNSUPPORTED ? RESULT_UNSUPPORTED : RESULT_READBACK_FAILED;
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

        Result result = StartReadback(job);
        if (result != RESULT_OK)
        {
            job->m_Capture.m_Result = result;
            dmAtomicStoreRelease32(&job->m_Done, 1);
        }
    }

    static void Finish(bool notify)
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

        free(capture.m_Bytes);
        delete job;
    }

    void Update()
    {
        if (g_Job && dmAtomicLoadAcquire32(&g_Job->m_Done))
        {
            Finish(true);
        }
    }

    void Finalize()
    {
        if (g_Job)
        {
            Finish(false);
        }
    }

}
