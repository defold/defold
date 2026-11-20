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

#include "iblc.h"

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
    };
    jint result = env->RegisterNatives(cls, methods, sizeof(methods) / sizeof(methods[0]));
    env->DeleteLocalRef(cls);
    return result == JNI_OK ? JNI_VERSION_1_8 : JNI_ERR;
}
