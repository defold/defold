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

#include <jni.h>
#include <stdlib.h>
#include <string.h>
#include <dmsdk/dlib/atomic.h>
#include <dlib/dstrings.h>
#include "iblc.h"

#if defined(__MACH__)
namespace dmIblc
{
    void RunOnMainThread(void (*callback)(void*), void* data);
}
#endif

static int32_atomic_t g_BakeInUse = 0;

struct BakeRequest
{
    dmIblc::Image        m_Source;
    dmIblc::BakeSettings m_Settings;
    dmIblc::Backend      m_Backend;
    dmIblc::BakeResult*  m_Baked;
    dmIblc::Result       m_Result;
    const char*          m_Operation;
    bool                 m_HostAcquired;

    BakeRequest() : m_Baked(0), m_Result(dmIblc::RESULT_OK), m_Operation("bake IBL"), m_HostAcquired(false)
    {
    }

    ~BakeRequest()
    {
        dmIblc::FreeImage(&m_Source);
        dmIblc::DeleteBakeResult(m_Baked);
        if (m_HostAcquired)
        {
            dmAtomicStore32(&g_BakeInUse, 0);
        }
    }

};

static void BakeOnHost(void* data)
{
    using namespace dmIblc;
    BakeRequest* request = (BakeRequest*)data;
    ContextParams params;
    params.m_Backend = request->m_Backend;
    if (params.m_Backend == BACKEND_AUTO)
    {
#if defined(__MACH__)
        params.m_Backend = BACKEND_METAL;
#else
        params.m_Backend = BACKEND_VULKAN;
#endif
    }

    if (params.m_Backend != BACKEND_METAL && params.m_Backend != BACKEND_VULKAN)
    {
        request->m_Result = RESULT_ADAPTER_UNSUPPORTED;
        return;
    }

    HContext context;
    request->m_Operation = "create IBL context";
    request->m_Result = NewContext(params, &context);
    if (request->m_Result != RESULT_OK)
    {
        return;
    }

    request->m_Operation = "bake IBL";
    request->m_Result = request->m_Source.m_Data ?
                        BakeIBL(context, request->m_Source, request->m_Settings, &request->m_Baked) :
                        BakeBrdfLut(context, request->m_Settings, &request->m_Baked);
    Result cleanup = DeleteContext(context);
    if (request->m_Result == RESULT_OK && cleanup != RESULT_OK)
    {
        request->m_Operation = "delete IBL context";
        request->m_Result = cleanup;
    }
}

static void ThrowBakeError(JNIEnv* env, dmIblc::Result result, const char* operation)
{
    char message[256];
    dmSnPrintf(message, sizeof(message), "Failed to %s: %s", operation, dmIblc::GetResultLiteral(result));
    jclass cls = env->FindClass("com/dynamo/bob/pipeline/IblcJni$BakeException");
    if (!cls)
    {
        return;
    }

    jmethodID constructor = env->GetMethodID(cls, "<init>", "(ILjava/lang/String;)V");
    if (!constructor)
    {
        return;
    }

    jstring text = env->NewStringUTF(message);
    if (!text)
    {
        return;
    }

    jthrowable error = (jthrowable)env->NewObject(cls, constructor, (jint)result, text);
    if (error)
    {
        env->Throw(error);
    }
}

static jobject CopyResult(JNIEnv* env, const dmIblc::BakeResult& result)
{
    jclass image_class = env->FindClass("com/dynamo/bob/pipeline/IblcJni$BakeImage");
    if (!image_class)
    {
        return 0;
    }

    jmethodID image_constructor = env->GetMethodID(image_class, "<init>", "(IIIIIFLjava/nio/ByteBuffer;)V");
    if (!image_constructor)
    {
        return 0;
    }

    jclass buffer_class = env->FindClass("java/nio/ByteBuffer");
    if (!buffer_class)
    {
        return 0;
    }

    jmethodID allocate = env->GetStaticMethodID(buffer_class, "allocateDirect", "(I)Ljava/nio/ByteBuffer;");
    if (!allocate)
    {
        return 0;
    }

    jobjectArray images = env->NewObjectArray(result.m_ImageCount, image_class, 0);
    if (!images)
    {
        return 0;
    }

    for (uint32_t i = 0; i < result.m_ImageCount; ++i)
    {
        const dmIblc::BakeImage& image = result.m_Images[i];
        // Java owns the allocation. Never expose a direct buffer over native result memory.
        jobject buffer = env->CallStaticObjectMethod(buffer_class, allocate, (jint)image.m_Image.m_DataSize);
        if (env->ExceptionCheck())
        {
            return 0;
        }

        void* pixels = buffer ? env->GetDirectBufferAddress(buffer) : 0;
        if (!pixels)
        {
            ThrowBakeError(env, dmIblc::RESULT_OUT_OF_MEMORY, "allocate IBL pixel buffer");
            return 0;
        }

        memcpy(pixels, image.m_Image.m_Data, image.m_Image.m_DataSize);
        jobject output = env->NewObject(image_class, image_constructor, (jint)image.m_Type, (jint)image.m_Face,
                                        (jint)image.m_MipLevel, (jint)image.m_Image.m_Width, (jint)image.m_Image.m_Height, (jfloat)image.m_Roughness, buffer);
        if (!output)
        {
            return 0;
        }

        env->SetObjectArrayElement(images, i, output);
        env->DeleteLocalRef(output);
        env->DeleteLocalRef(buffer);
        if (env->ExceptionCheck())
        {
            return 0;
        }
    }

    jclass result_class = env->FindClass("com/dynamo/bob/pipeline/IblcJni$BakeResult");
    if (!result_class)
    {
        return 0;
    }

    jmethodID constructor = env->GetMethodID(result_class, "<init>", "(IIIIIIIIZI[F[Lcom/dynamo/bob/pipeline/IblcJni$BakeImage;)V");
    if (!constructor)
    {
        return 0;
    }

    jfloatArray sh = env->NewFloatArray(27);
    if (!sh)
    {
        return 0;
    }

    env->SetFloatArrayRegion(sh, 0, 27, result.m_DiffuseSH);
    if (env->ExceptionCheck())
    {
        return 0;
    }

    return env->NewObject(result_class, constructor, (jint)result.m_Backend, (jint)result.m_SourceWidth,
                          (jint)result.m_SourceHeight, (jint)result.m_Settings.m_CubeSize, (jint)result.m_Settings.m_IrradianceSize,
                          (jint)result.m_Settings.m_BrdfSize, (jint)result.m_Settings.m_SampleCount, (jint)result.m_Settings.m_MinSpecularSize,
                          (jboolean)result.m_Settings.m_IncludeBrdfLut, (jint)result.m_SpecularMipCount, sh, images);
}

static jobject JNICALL Bake(JNIEnv* env, jclass, jbyteArray hdr, jint backend, jint cube, jint irradiance, jint brdf, jint samples, jint min_size, jboolean include_brdf)
{
    using namespace dmIblc;
    // The private JNI entry point reserves null for a standalone BRDF bake.
    if ((hdr && !env->GetArrayLength(hdr)) || min_size < 1 || (min_size & (min_size - 1)) || backend < BACKEND_AUTO || backend > BACKEND_WEBGPU ||
        cube < 2 || (cube & (cube - 1)) || irradiance < 1 || brdf < 1 || samples < 1 || samples > 4096)
    {
        ThrowBakeError(env, RESULT_INVALID_ARGUMENT, "validate IBL request");
        return 0;
    }

    BakeRequest request;
    // Do not wait on a mutex: a GUI-thread caller could otherwise deadlock a
    // worker already waiting for the main-thread dispatch. Also serialize HDR
    // decoding, which uses process-wide image-loader settings.
    if (dmAtomicCompareStore32(&g_BakeInUse, 1, 0) != 0)
    {
        ThrowBakeError(env, RESULT_CONTEXT_IN_USE, "acquire IBL host");
        return 0;
    }

    request.m_HostAcquired = true;
    request.m_Backend = (Backend)backend;
    request.m_Settings.m_CubeSize = cube;
    request.m_Settings.m_IrradianceSize = irradiance;
    request.m_Settings.m_BrdfSize = brdf;
    request.m_Settings.m_SampleCount = samples;
    request.m_Settings.m_MinSpecularSize = min_size;
    request.m_Settings.m_IncludeBrdfLut = include_brdf;
    if (hdr)
    {
        jsize length = env->GetArrayLength(hdr);
        void* bytes = malloc(length);
        if (!bytes)
        {
            ThrowBakeError(env, RESULT_OUT_OF_MEMORY, "copy HDR input");
            return 0;
        }

        env->GetByteArrayRegion(hdr, 0, length, (jbyte*)bytes);
        if (env->ExceptionCheck())
        {
            free(bytes);
            return 0;
        }

        request.m_Result = LoadHDR(bytes, length, &request.m_Source);
        free(bytes);
        if (request.m_Result != RESULT_OK)
        {
            ThrowBakeError(env, request.m_Result, "decode HDR input");
            return 0;
        }
    }

    // Only native data crosses threads; all JNI operations stay on the caller.
#if defined(__MACH__)
    dmIblc::RunOnMainThread(BakeOnHost, &request);
#else
    BakeOnHost(&request);
#endif
    if (request.m_Result != RESULT_OK)
    {
        ThrowBakeError(env, request.m_Result, request.m_Operation);
        return 0;
    }

    return CopyResult(env, *request.m_Baked);
}

static jstring JNICALL GetVersion(JNIEnv* env, jclass)
{
    return env->NewStringUTF(dmIblc::GetVersion());
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*)
{
    JNIEnv* env;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_8) != JNI_OK)
    {
        return JNI_ERR;
    }

    jclass cls = env->FindClass("com/dynamo/bob/pipeline/IblcJni");
    if (!cls)
    {
        return JNI_ERR;
    }

    static const JNINativeMethod methods[] = {
        { (char*)"GetVersion", (char*)"()Ljava/lang/String;", reinterpret_cast<void*>(GetVersion) },
        { (char*)"BakeInternal", (char*)"([BIIIIIIZ)Lcom/dynamo/bob/pipeline/IblcJni$BakeResult;", reinterpret_cast<void*>(Bake) },
    };
    jint result = env->RegisterNatives(cls, methods, sizeof(methods) / sizeof(methods[0]));
    env->DeleteLocalRef(cls);
    return result == JNI_OK ? JNI_VERSION_1_8 : JNI_ERR;
}
