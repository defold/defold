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

#ifndef DM_SCREENSHOT_H
#define DM_SCREENSHOT_H

#include <dmsdk/dlib/buffer.h>
#include <dlib/memprofile.h>
#include <dmsdk/graphics/graphics.h>

namespace dmScreenshot
{
#if defined(DM_MEMORY_SCOPES)
    inline HMemoryScope GetMemoryScope()
    {
        static const HMemoryScope scope = MemoryScopeRegister(MemoryScopeRegister(0, "Extension"), "Screenshot");
        return scope;
    }

#endif

    const uint32_t MAX_AFTER_FRAMES = 600;
    const uint32_t MAX_PATH_SIZE = 1024;

    inline bool IsValidResolutionMultiplier(double multiplier)
    {
        return multiplier >= 0.01 && multiplier <= 1.0;
    }

    enum Result
    {
        RESULT_OK,
        RESULT_BUSY,
        RESULT_UNSUPPORTED,
        RESULT_INVALID_ARGUMENT,
        RESULT_INVALID_TARGET,
        RESULT_FRAME_PASSED,
        RESULT_FRAME_MISSED,
        RESULT_READBACK_FAILED,
        RESULT_RESIZE_LIMIT,
        RESULT_ENCODE_FAILED,
        RESULT_WRITE_FAILED,
        RESULT_OUT_OF_MEMORY,
        RESULT_COUNT
    };

    enum Output
    {
        OUTPUT_PNG_FILE,
        OUTPUT_RGBA_BUFFER, // Defold buffer with one four-component UINT8 stream.
        OUTPUT_RGBA_BYTES,  // Owned byte array for the HTTP response worker.
    };

    struct CaptureParams
    {
        const char*               m_Path;
        Output                    m_Output;
        dmGraphics::HRenderTarget m_RenderTarget;
        double                    m_ResolutionMultiplier;
        uint32_t                  m_AfterFrames;
        uint32_t                  m_Frame; // Absolute engine frame, or zero for relative scheduling.
        bool                      m_ComputeHash;
    };

    struct CaptureResult
    {
        const char*       m_Path;
        dmBuffer::HBuffer m_Buffer;
        uint8_t*          m_Bytes;
        Result            m_Result;
        uint32_t          m_EngineFrame;
        uint32_t          m_Width;
        uint32_t          m_Height;
        uint32_t          m_Size;
        char              m_Sha256[65];
    };

    // On success the callback may take its output by clearing m_Buffer or m_Bytes.
    // Destroy a transferred buffer with dmBuffer::Destroy and release a byte array with free.
    typedef void (*FComplete)(void* context, CaptureResult& capture);

    // All calls run on the engine thread. The slot is free when the callback runs,
    // so it can immediately request another capture.
    Result      Capture(const CaptureParams& params, FComplete complete, void* context);
    // Cancel the matching request before readback without invoking its completion callback.
    bool        CancelPendingCapture(Output output, void* context);
    bool        IsBackbufferReadbackSupported();
    const char* GetResultString(Result result);
    uint32_t    GetCompletedFrameCount();
    void        PostRender();
    // Update only the capture with this callback. The extension passes 0 to update any capture.
    void        Update(FComplete owner);
    void        Finalize();
}

#endif
