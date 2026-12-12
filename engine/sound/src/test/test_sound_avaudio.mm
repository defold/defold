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

#include <stdint.h>
#include <string.h>
#include <assert.h>

#include <dlib/array.h>
#include <jc_test/jc_test.h>

#include "../sound.h"
#include "../sound_private.h"
#include "test/mono_tone_440_48000_12000.wav.embed.h"

#import <TargetConditionals.h>
#import <AVFoundation/AVFoundation.h>
#import <objc/runtime.h>

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_IOS)

namespace dmSound
{
    extern DeviceType* g_FirstDevice;
}

namespace
{
    // Mirror the prefix of dmDeviceAVAudio::AVAudioDevice through m_Started.
    struct TestAVAudioDevice
    {
        AVAudioEngine*              m_Engine;
        AVAudioPlayerNode*          m_Player;
        AVAudioFormat*              m_Format;
        dmArray<AVAudioPCMBuffer*>  m_AllBuffers;
        dmArray<AVAudioPCMBuffer*>  m_FreeBuffers;
        uint32_t                    m_MixRate;
        uint32_t                    m_FramesPerBuffer;
        uint32_t                    m_BufferCount;
        uint32_t                    m_MaxBufferCount;
        bool                        m_Started;
    };

    struct MethodPatch
    {
        Class  m_Class;
        SEL    m_Selector;
        Method m_Method;
        IMP    m_OriginalImp;
    };

    static AVAudioEngine*   g_StopEngineAfterStart      = nil;
    static AVAudioMixerNode* g_FakeMainMixerNode         = nil;
    static bool             g_EngineStoppedAfterRestart = false;
    static bool             g_FakeEngineRunning         = false;
    static bool             g_FakePlayerPlaying         = false;
    static bool             g_FailPlayerStart           = false;
    static uint32_t         g_PlayerStartFailures       = 0;
    static uint32_t         g_QueuedNonSilentBuffers    = 0;
    static float            g_FakeOutputVolume          = 1.0f;
    static uint32_t (*g_FreeBufferSlots)(dmSound::HDevice device);

    static MethodPatch PatchMethod(Class cls, SEL selector, IMP replacement)
    {
        Method method = class_getInstanceMethod(cls, selector);
        assert(method);
        MethodPatch patch = { cls, selector, method, method_getImplementation(method) };
        method_setImplementation(method, replacement);
        return patch;
    }

    static void RestoreMethod(const MethodPatch& patch)
    {
        method_setImplementation(patch.m_Method, patch.m_OriginalImp);
    }

    static id TestInit(id self, SEL selector)
    {
        return self;
    }

    static void TestDealloc(id self, SEL selector)
    {
    }

    static void TestNoop(id self, SEL selector)
    {
    }

    static void TestNoopId(id self, SEL selector, id object)
    {
    }

    static void TestConnect(id self, SEL selector, id node1, id node2, id format)
    {
    }

    static BOOL TestEngineStartAndReturnError(id self, SEL selector, NSError** error)
    {
        g_FakeEngineRunning = true;
        if (g_StopEngineAfterStart == self)
        {
            g_FakeEngineRunning = false;
            g_EngineStoppedAfterRestart = true;
        }
        return YES;
    }

    static BOOL TestEngineIsRunning(id self, SEL selector)
    {
        return g_FakeEngineRunning ? YES : NO;
    }

    static void TestEngineStop(id self, SEL selector)
    {
        g_FakeEngineRunning = false;
    }

    static AVAudioMixerNode* TestMainMixerNode(id self, SEL selector)
    {
        return g_FakeMainMixerNode;
    }

    static void TestPlayerPlay(id self, SEL selector)
    {
        if (!g_FakeEngineRunning)
        {
            [NSException raise:@"com.apple.coreaudio.avfaudio" format:@"required condition is false: _engine->IsRunning()"];
        }
        g_FakePlayerPlaying = true;
    }

    static BOOL TestPlayerPlayAndReturnError(id self, SEL selector, NSError** error)
    {
        if (g_FailPlayerStart && g_FakeEngineRunning)
        {
            if (!error)
            {
                [NSException raise:@"com.apple.coreaudio.avfaudio" format:@"player did not see an IO cycle."];
            }

            *error = [NSError errorWithDomain:@"com.apple.coreaudio.avfaudio" code:kAudioUnitErr_CannotDoInCurrentContext userInfo:nil];
            ++g_PlayerStartFailures;
            return NO;
        }

        TestPlayerPlay(self, selector);
        return YES;
    }

    static void TestPlayerStop(id self, SEL selector)
    {
        g_FakePlayerPlaying = false;
    }

    static BOOL TestPlayerIsPlaying(id self, SEL selector)
    {
        return g_FakePlayerPlaying ? YES : NO;
    }

    static void TestScheduleBuffer(id self, SEL selector, AVAudioPCMBuffer* buffer, AVAudioNodeCompletionHandler completion)
    {
        const float* samples = buffer.floatChannelData[0];
        for (uint32_t i = 0; i < buffer.frameLength; ++i)
        {
            if (samples[i] != 0.0f)
            {
                ++g_QueuedNonSilentBuffers;
                break;
            }
        }

        completion();
    }

    static void TestScheduleDrainBuffer(id self, SEL selector, AVAudioPCMBuffer* buffer, AVAudioPlayerNodeCompletionCallbackType type, AVAudioPlayerNodeCompletionHandler completion)
    {
        completion(type);
    }

    static void TestSetRenderingAlgorithm(id self, SEL selector, AVAudio3DMixingRenderingAlgorithm algorithm)
    {
    }

    static float TestMixerOutputVolume(id self, SEL selector)
    {
        return g_FakeOutputVolume;
    }

    static void TestSetMixerOutputVolume(id self, SEL selector, float volume)
    {
        g_FakeOutputVolume = volume;
    }

    // Scoped fake AVAudio runtime. This keeps the regression deterministic on
    // hosts where AVFoundation cannot create real audio components.
    class FakeAVAudioRuntimeScope
    {
    public:
        FakeAVAudioRuntimeScope()
        : m_PatchCount(0)
        , m_FakeMixer(nil)
        {
            AddPatch([AVAudioPlayerNode class], @selector(init), (IMP)TestInit);
            AddPatch([AVAudioPlayerNode class], @selector(dealloc), (IMP)TestDealloc);
            AddPatch([AVAudioPlayerNode class], @selector(play), (IMP)TestPlayerPlay);
            if (@available(macOS 27.0, iOS 27.0, *))
            {
                AddPatch([AVAudioPlayerNode class], @selector(playAndReturnError:), (IMP)TestPlayerPlayAndReturnError);
            }

            AddPatch([AVAudioPlayerNode class], @selector(stop), (IMP)TestPlayerStop);
            AddPatch([AVAudioPlayerNode class], @selector(reset), (IMP)TestNoop);
            AddPatch([AVAudioPlayerNode class], @selector(isPlaying), (IMP)TestPlayerIsPlaying);
            AddPatch([AVAudioPlayerNode class], @selector(scheduleBuffer:completionHandler:), (IMP)TestScheduleBuffer);
            AddPatch([AVAudioPlayerNode class], @selector(scheduleBuffer:completionCallbackType:completionHandler:), (IMP)TestScheduleDrainBuffer);
            AddPatch([AVAudioPlayerNode class], @selector(setRenderingAlgorithm:), (IMP)TestSetRenderingAlgorithm);

            AddPatch([AVAudioMixerNode class], @selector(init), (IMP)TestInit);
            AddPatch([AVAudioMixerNode class], @selector(dealloc), (IMP)TestDealloc);
            AddPatch([AVAudioMixerNode class], @selector(outputVolume), (IMP)TestMixerOutputVolume);
            AddPatch([AVAudioMixerNode class], @selector(setOutputVolume:), (IMP)TestSetMixerOutputVolume);

            m_FakeMixer = [[AVAudioMixerNode alloc] init];
            g_FakeMainMixerNode = m_FakeMixer;

            AddPatch([AVAudioEngine class], @selector(mainMixerNode), (IMP)TestMainMixerNode);
            AddPatch([AVAudioEngine class], @selector(attachNode:), (IMP)TestNoopId);
            AddPatch([AVAudioEngine class], @selector(connect:to:format:), (IMP)TestConnect);
            AddPatch([AVAudioEngine class], @selector(detachNode:), (IMP)TestNoopId);
            AddPatch([AVAudioEngine class], @selector(startAndReturnError:), (IMP)TestEngineStartAndReturnError);
            AddPatch([AVAudioEngine class], @selector(stop), (IMP)TestEngineStop);
            AddPatch([AVAudioEngine class], @selector(isRunning), (IMP)TestEngineIsRunning);

            g_StopEngineAfterStart = nil;
            g_EngineStoppedAfterRestart = false;
            g_FakeEngineRunning = false;
            g_FakePlayerPlaying = false;
            g_FailPlayerStart = false;
            g_PlayerStartFailures = 0;
            g_QueuedNonSilentBuffers = 0;
            g_FakeOutputVolume = 1.0f;
        }

        ~FakeAVAudioRuntimeScope()
        {
            [m_FakeMixer release];
            for (uint32_t i = m_PatchCount; i > 0; --i)
            {
                RestoreMethod(m_Patches[i - 1]);
            }
            g_StopEngineAfterStart = nil;
            g_FakeMainMixerNode = nil;
            g_EngineStoppedAfterRestart = false;
            g_FakeEngineRunning = false;
            g_FakePlayerPlaying = false;
            g_FailPlayerStart = false;
            g_PlayerStartFailures = 0;
            g_QueuedNonSilentBuffers = 0;
            g_FakeOutputVolume = 1.0f;
        }

    private:
        void AddPatch(Class cls, SEL selector, IMP replacement)
        {
            assert(m_PatchCount < sizeof(m_Patches) / sizeof(m_Patches[0]));
            m_Patches[m_PatchCount++] = PatchMethod(cls, selector, replacement);
        }

        MethodPatch      m_Patches[32];
        uint32_t         m_PatchCount;
        AVAudioMixerNode* m_FakeMixer;
    };

    static uint32_t ReconfigureAfterSlotCheck(dmSound::HDevice device)
    {
        uint32_t slots = g_FreeBufferSlots(device);
        TestAVAudioDevice* av_device = (TestAVAudioDevice*)device;
        g_FailPlayerStart = true;
        [[NSNotificationCenter defaultCenter] postNotificationName:AVAudioEngineConfigurationChangeNotification object:av_device->m_Engine];
        return slots;
    }

    static dmSound::DeviceType* FindSoundDevice(const char* name)
    {
        dmSound::DeviceType* device_type = dmSound::g_FirstDevice;
        while (device_type)
        {
            if (strcmp(device_type->m_Name, name) == 0)
            {
                return device_type;
            }
            device_type = device_type->m_Next;
        }
        return 0;
    }
}

#if TARGET_OS_IPHONE
extern "C" int dmSoundTestConfigureIOSAudioSessionForPlayback()
{
    AVAudioSession* session = [AVAudioSession sharedInstance];
    NSError* error = nil;
    if (![session setCategory:AVAudioSessionCategoryPlayback error:&error])
    {
        return -1;
    }
    if (![session setActive:YES error:&error])
    {
        return -1;
    }
    return 0;
}
#endif

enum AVAudioStartFailure
{
    ENGINE_STOPPED_AFTER_RESTART,
    MISSING_IO_ON_RESTART,
    MISSING_IO_ON_START
};

static int TestAVAudioStartFailure(AVAudioStartFailure failure)
{
    FakeAVAudioRuntimeScope fake_avaudio_runtime;

    dmSound::DeviceType* device_type = FindSoundDevice("default");
    if (!device_type)
    {
        return -1;
    }

    dmSound::OpenDeviceParams params;
    params.m_BufferCount = 3;
    params.m_FrameCount = 512;

    dmSound::HDevice device = 0;
    dmSound::Result open_result = device_type->m_Open(&params, &device);
    if (open_result != dmSound::RESULT_OK || !device)
    {
        return 0;
    }

    TestAVAudioDevice* av_device = (TestAVAudioDevice*)device;
    g_FailPlayerStart = failure == MISSING_IO_ON_START;
    device_type->m_DeviceStart(device);
    if (failure != MISSING_IO_ON_START)
    {
        if (!av_device->m_Started)
        {
            device_type->m_Close(device);
            return -1;
        }

        g_StopEngineAfterStart = failure == ENGINE_STOPPED_AFTER_RESTART ? av_device->m_Engine : nil;
        g_FailPlayerStart = failure == MISSING_IO_ON_RESTART;
        [[NSNotificationCenter defaultCenter] postNotificationName:AVAudioEngineConfigurationChangeNotification object:av_device->m_Engine];
    }

    uint32_t free_slots = device_type->m_FreeBufferSlots(device);
    if (free_slots != 0 || av_device->m_Started || g_FakeEngineRunning || g_FakePlayerPlaying || g_FakeOutputVolume != 1.0f)
    {
        device_type->m_Close(device);
        return -1;
    }

    int16_t samples[512 * 2] = {};
    dmSound::Result queue_result = device_type->m_Queue(device, samples, params.m_FrameCount);
    bool expected_failure = failure == ENGINE_STOPPED_AFTER_RESTART ? g_EngineStoppedAfterRestart : g_PlayerStartFailures == 1;
    device_type->m_Close(device);
    return expected_failure && queue_result == dmSound::RESULT_DEVICE_LOST ? 1 : -1;
}

extern "C" int dmSoundTestAVAudioReconfigureHandlesEngineStoppedAfterRestart()
{
    return TestAVAudioStartFailure(ENGINE_STOPPED_AFTER_RESTART);
}

extern "C" int dmSoundTestAVAudioHandlesMissingIOCycle(bool reconfigure)
{
    if (@available(macOS 27.0, iOS 27.0, *))
    {
        return TestAVAudioStartFailure(reconfigure ? MISSING_IO_ON_RESTART : MISSING_IO_ON_START);
    }

    return 0;
}

extern "C" void dmSoundTestAVAudioPreservesShortSound(bool fail_on_queue)
{
    if (@available(macOS 27.0, iOS 27.0, *))
    {
        FakeAVAudioRuntimeScope fake_avaudio_runtime;
        dmSound::InitializeParams params;
        params.m_UseThread = false;
        params.m_FrameCount = 512;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

        dmSound::HSoundData data;
        dmSound::HSoundInstance instance;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_48000_12000_WAV, MONO_TONE_440_48000_12000_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &data, 0));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));

        // The last 10 ms fit in one buffer, so one discarded mix would lose the entire sound.
        const uint32_t start_frame = 12000 - 480;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartFrame(instance, start_frame));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));

        if (fail_on_queue)
        {
            dmSound::DeviceType* device_type = FindSoundDevice("default");
            g_FreeBufferSlots = device_type->m_FreeBufferSlots;
            device_type->m_FreeBufferSlots = ReconfigureAfterSlotCheck;
            dmSound::Result result = dmSound::Update();
            device_type->m_FreeBufferSlots = g_FreeBufferSlots;
            g_FreeBufferSlots = 0;
            EXPECT_EQ(dmSound::RESULT_DEVICE_LOST, result);
            EXPECT_FALSE(dmSound::IsPlaying(instance));

            // The component can release the finished sound before the device recovers.
            EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
            EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
        }
        else
        {
            g_FailPlayerStart = true;
            EXPECT_EQ(dmSound::RESULT_OK, dmSound::Update());
            EXPECT_EQ((int64_t)start_frame, dmSound::GetInternalPos(instance));
            EXPECT_TRUE(dmSound::IsPlaying(instance));
        }

        EXPECT_EQ(1u, g_PlayerStartFailures);
        EXPECT_EQ(0u, g_QueuedNonSilentBuffers);

        // A second failed start must leave the sound available for the next update.
        EXPECT_EQ(dmSound::RESULT_OK, dmSound::Update());
        EXPECT_EQ(2u, g_PlayerStartFailures);
        EXPECT_EQ(0u, g_QueuedNonSilentBuffers);
        g_FailPlayerStart = false;
        EXPECT_EQ(dmSound::RESULT_OK, dmSound::Update());
        EXPECT_EQ(1u, g_QueuedNonSilentBuffers);
        if (!fail_on_queue)
        {
            EXPECT_FALSE(dmSound::IsPlaying(instance));
            EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
            EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
        }

        EXPECT_EQ(dmSound::RESULT_NOTHING_TO_PLAY, dmSound::Update());
        EXPECT_EQ(1u, g_QueuedNonSilentBuffers);
        EXPECT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
    }
    else
    {
        SKIP();
    }
}

#endif // defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_IOS)
