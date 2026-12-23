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
#include <jc_test/jc_test.h>

#include "../sound_openal.cpp"
#include "test/tone_mono_22050.ogg.embed.h"

static dmSound::Result ReadLoopingVorbis(void* context, uint32_t offset, uint32_t size, void* out, uint32_t* read)
{
    uint32_t* eof_reads = (uint32_t*)context;
    if (offset >= TONE_MONO_22050_OGG_SIZE)
    {
        *read = 0;
        // Allow a single repeat to finish normally. Bound a broken infinite repeat on its third consecutive EOF.
        ++(*eof_reads);
        return *eof_reads > 2 ? dmSound::RESULT_NO_DATA : dmSound::RESULT_END_OF_STREAM;
    }

    *eof_reads = 0;
    *read = dmMath::Min(size, TONE_MONO_22050_OGG_SIZE - offset);
    memcpy(out, TONE_MONO_22050_OGG + offset, *read);
    return *read < size ? dmSound::RESULT_PARTIAL_DATA : dmSound::RESULT_OK;
}

// A direct stream must queue the short tail and restart at byte zero on both finite and infinite repeats.
TEST(SoundDecoder, VorbisOpenALDirectStreamLoops)
{
    dmSound::InitializeParams params;
    params.m_UseThread = false;
    params.m_MasterGain = 0.0f;
    params.m_MaxSources = 1;
    params.m_MaxBuffers = 12; // Enough space for two complete passes and the start of a third in one update.
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::SoundSystem* sound = dmSound::g_SoundSystem;
    // Core OpenAL accepts arbitrary bytes in MONO8 buffers. Stand in for the optional Vorbis format and EOS flag.
    sound->m_DirectStreamingFormat[dmSound::SOUND_DATA_TYPE_OGG_VORBIS] = AL_FORMAT_MONO8;
    sound->m_Eos = AL_SOURCE_RELATIVE;

    const int8_t repeats[] = { 1, -1 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(repeats); ++i)
    {
        uint32_t eof_reads = 0;
        dmSound::HSoundData data;
        dmSound::HSoundInstance instance;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadLoopingVorbis, &eof_reads, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetLooping(instance, true, repeats[i]));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
        uint32_t first_buffer = instance->m_BufferPtr;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());

        ALint queued = 0;
        alGetSourcei(sound->m_Sources[0], AL_BUFFERS_QUEUED, &queued);
        uint32_t submitted = 0;
        for (ALint b = 0; b < queued; ++b)
        {
            uint32_t buffer = (first_buffer + b) % sound->m_BuffersPerSource;
            ALint size = 0;
            alGetBufferi(sound->m_Buffers[buffer], AL_SIZE, &size);
            ASSERT_GT(size, 0);
            ASSERT_LE((uint32_t)size, sound->m_MaxBufferSize);
            const uint8_t* bytes = (const uint8_t*)sound->m_BufferData + buffer * sound->m_MaxBufferSize;
            uint32_t offset = submitted % TONE_MONO_22050_OGG_SIZE;
            uint32_t tail = dmMath::Min((uint32_t)size, TONE_MONO_22050_OGG_SIZE - offset);
            ASSERT_EQ(0, memcmp(bytes, TONE_MONO_22050_OGG + offset, tail));
            ASSERT_EQ(0, memcmp(bytes + tail, TONE_MONO_22050_OGG, size - tail));
            submitted += size;
        }

        EXPECT_EQ(repeats[i] < 0, (bool)instance->m_Playing);
        if (repeats[i] == 1)
        {
            EXPECT_EQ(2 * TONE_MONO_22050_OGG_SIZE, submitted);
        }
        else
        {
            EXPECT_GT(submitted, 2 * TONE_MONO_22050_OGG_SIZE);
            EXPECT_EQ(sound->m_BuffersPerSource, queued);
        }

        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    }

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}
