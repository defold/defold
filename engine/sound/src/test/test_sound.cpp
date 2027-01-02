// Copyright 2020-2027 The Defold Foundation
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

#include <stdlib.h>
#include <string.h>
#include <set>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dlib/array.h>
#include <dlib/dstrings.h>
#include <dlib/hash.h>
#include <dlib/log.h>
#include <dlib/math.h>
#include <dlib/memory.h>
#include <dlib/memprofile.h>
#include <dlib/message.h>
#include <dlib/mutex.h>
#include <dlib/time.h>
#include <dlib/thread.h> // DM_HAS_THREADS
#include "../sound.h"
#include "../sound_private.h"
#include "../sound_codec.h"
#include "../sound_decoder.h"
#include "../dsp/sound_pfb.h"
#include "stb_vorbis/stb_vorbis.h"
#include "test/explosion_low_mono.ogg.embed.h"

#include "test/mono_tone_2000_22050_5512.wav.embed.h"
#include "test/mono_tone_2000_22050_44100.wav.embed.h"
#include "test/mono_tone_2000_32000_8000.wav.embed.h"
#include "test/mono_tone_2000_32000_64000.wav.embed.h"
#include "test/mono_tone_2000_44000_11000.wav.embed.h"
#include "test/mono_tone_2000_44000_88000.wav.embed.h"
#include "test/mono_tone_2000_44100_11025.wav.embed.h"
#include "test/mono_tone_2000_44100_88200.wav.embed.h"
#include "test/mono_tone_440_22050_5512.wav.embed.h"
#include "test/mono_tone_440_32000_8000.wav.embed.h"
#include "test/mono_tone_440_44000_11000.wav.embed.h"
#include "test/mono_tone_440_44000_88000.wav.embed.h"
#include "test/mono_tone_440_44100_11025.wav.embed.h"
#include "test/mono_tone_440_48000_12000.wav.embed.h"
#include "test/mono_tone_440_44100_88200.wav.embed.h"
#include "test/mono_tone_2000_48000_12000.wav.embed.h"
#include "test/stereo_tone_2000_22050_5512.wav.embed.h"
#include "test/stereo_tone_2000_22050_44100.wav.embed.h"
#include "test/stereo_tone_2000_32000_8000.wav.embed.h"
#include "test/stereo_tone_2000_32000_64000.wav.embed.h"
#include "test/stereo_tone_2000_44000_11000.wav.embed.h"
#include "test/stereo_tone_2000_44000_88000.wav.embed.h"
#include "test/stereo_tone_2000_44100_11025.wav.embed.h"
#include "test/stereo_tone_2000_44100_88200.wav.embed.h"
#include "test/stereo_tone_440_22050_5512.wav.embed.h"
#include "test/stereo_tone_440_22050_44100.wav.embed.h"
#include "test/stereo_tone_440_32000_8000.wav.embed.h"
#include "test/stereo_tone_440_32000_64000.wav.embed.h"
#include "test/stereo_tone_440_44000_11000.wav.embed.h"
#include "test/stereo_tone_440_44000_88000.wav.embed.h"
#include "test/stereo_tone_440_44100_11025.wav.embed.h"
#include "test/stereo_tone_440_44100_88200.wav.embed.h"
#include "test/stereo_tone_440_48000_12000.wav.embed.h"
#include "test/stereo_tone_440_96000_24000.wav.embed.h"
#include "test/stereo_tone_2000_48000_12000.wav.embed.h"

#include "test/mono_tone_440_22050_44100.wav.embed.h"
#include "test/mono_tone_440_32000_64000.wav.embed.h"
#include "test/mono_toneramp_440_32000_64000.wav.embed.h"

#include "test/mono_resample_framecount_16000.ogg.embed.h"
#include "test/mono_resample_framecount_16000.opus.embed.h"
#include "test/mono_resample_framecount_16000_adpcm.wav.embed.h"

#include "test/mono_dc_44100_88200.wav.embed.h"

#include "test/def2938.wav.embed.h"

extern unsigned char CLICK_TRACK_OGG[];
extern uint32_t CLICK_TRACK_OGG_SIZE;
extern unsigned char CLICK_TRACK_OPUS[];
extern uint32_t CLICK_TRACK_OPUS_SIZE;
extern unsigned char DRUMLOOP_WAV[];
extern uint32_t DRUMLOOP_WAV_SIZE;
extern unsigned char ONEFOOTSTEP_WAV[];
extern uint32_t ONEFOOTSTEP_WAV_SIZE;
extern unsigned char LAYER_GUITAR_A_OGG[];
extern uint32_t LAYER_GUITAR_A_OGG_SIZE;
extern unsigned char OSC2_SIN_440HZ_WAV[];
extern uint32_t OSC2_SIN_440HZ_WAV_SIZE;
extern unsigned char DOOR_OPENING_WAV[];
extern uint32_t DOOR_OPENING_WAV_SIZE;
extern unsigned char TONE_MONO_22050_OGG[];
extern uint32_t TONE_MONO_22050_OGG_SIZE;
extern unsigned char BOOSTER_ON_SFX_WAV[];
extern uint32_t BOOSTER_ON_SFX_WAV_SIZE;
extern unsigned char MONO_RESAMPLE_FRAMECOUNT_16000_OGG[];
extern uint32_t MONO_RESAMPLE_FRAMECOUNT_16000_OGG_SIZE;
extern unsigned char MONO_RESAMPLE_FRAMECOUNT_16000_OPUS[];
extern uint32_t MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE;
extern unsigned char MUSIC_OPUS[];
extern uint32_t MUSIC_OPUS_SIZE;
extern unsigned char AMBIENCE_OPUS[];
extern uint32_t AMBIENCE_OPUS_SIZE;
extern unsigned char MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV[];
extern uint32_t MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV_SIZE;
extern unsigned char MUSIC_ADPCM_WAV[];
extern uint32_t MUSIC_ADPCM_WAV_SIZE;
extern unsigned char AMBIENCE_ADPCM_WAV[];
extern uint32_t AMBIENCE_ADPCM_WAV_SIZE;

static uint32_t ReadLE32(const uint8_t* src)
{
    return src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16) | ((uint32_t)src[3] << 24);
}

static void WriteLE32(uint8_t* dst, uint32_t value)
{
    dst[0] = (uint8_t)value;
    dst[1] = (uint8_t)(value >> 8);
    dst[2] = (uint8_t)(value >> 16);
    dst[3] = (uint8_t)(value >> 24);
}

static void PushLE32(dmArray<uint8_t>& out, uint32_t value)
{
    uint8_t bytes[4];
    WriteLE32(bytes, value);
    out.PushArray(bytes, sizeof(bytes));
}

static void PushPacketLacing(dmArray<uint8_t>& out, uint32_t packet_size)
{
    while (packet_size >= 255)
    {
        out.Push(255);
        packet_size -= 255;
    }
    out.Push((uint8_t)packet_size);
}

static uint32_t OggCrcUpdate(uint32_t crc, uint8_t value)
{
    crc ^= (uint32_t)value << 24;
    for (uint32_t i = 0; i < 8; ++i)
    {
        crc = (crc & 0x80000000) ? (crc << 1) ^ 0x04c11db7 : crc << 1;
    }
    return crc;
}

static uint32_t OggCrc(const uint8_t* data, uint32_t size)
{
    uint32_t crc = 0;
    for (uint32_t i = 0; i < size; ++i)
    {
        crc = OggCrcUpdate(crc, data[i]);
    }
    return crc;
}

static bool GetOggPage(const uint8_t* data, uint32_t size, uint32_t page_index, uint32_t* page_offset, uint32_t* page_size)
{
    uint32_t offset = 0;
    for (uint32_t i = 0; offset + 27 <= size; ++i)
    {
        if (memcmp(data + offset, "OggS", 4) != 0)
            return false;

        uint32_t segment_count = data[offset + 26];
        if (offset + 27 + segment_count > size)
            return false;

        uint32_t body_size = 0;
        for (uint32_t s = 0; s < segment_count; ++s)
        {
            body_size += data[offset + 27 + s];
        }

        uint32_t total_size = 27 + segment_count + body_size;
        if (offset + total_size > size)
            return false;

        if (i == page_index)
        {
            *page_offset = offset;
            *page_size = total_size;
            return true;
        }

        offset += total_size;
    }

    return false;
}

static bool MakeOggWithLargeVorbisComment(const uint8_t* src, uint32_t src_size, uint32_t full_pages, dmArray<uint8_t>& out)
{
    uint32_t page_offset;
    uint32_t old_page_size;
    if (!GetOggPage(src, src_size, 1, &page_offset, &old_page_size))
        return false;

    uint32_t old_segment_count = src[page_offset + 26];
    const uint8_t* old_segments = src + page_offset + 27;

    uint32_t first_packet_size = 0;
    uint32_t first_packet_segment_count = 0;
    for (uint32_t i = 0; i < old_segment_count; ++i)
    {
        first_packet_size += old_segments[i];
        ++first_packet_segment_count;
        if (old_segments[i] < 255)
            break;
    }

    if (first_packet_segment_count == old_segment_count)
        return false;

    uint32_t old_body_size = old_page_size - 27 - old_segment_count;
    uint32_t body_offset = page_offset + 27 + old_segment_count;
    uint32_t comment_offset = body_offset;
    uint32_t comment_end = comment_offset + first_packet_size;

    if (comment_end > src_size || first_packet_size < 8 || src[comment_offset] != 3 || memcmp(src + comment_offset + 1, "vorbis", 6) != 0)
        return false;

    const uint32_t full_page_body = 255 * 255;
    const uint32_t large_comment_size = full_pages * full_page_body + 20 * 1024;
    const char* comment_prefix = "id3v2_priv.XMP=";
    const uint32_t comment_prefix_size = (uint32_t)strlen(comment_prefix);

    dmArray<uint8_t> comment;
    comment.SetCapacity(7 + 3 * sizeof(uint32_t) + large_comment_size + 1);
    comment.PushArray(src + comment_offset, 7);
    PushLE32(comment, 0); // Empty vendor.
    PushLE32(comment, 1);
    PushLE32(comment, large_comment_size);
    for (uint32_t i = 0; i < large_comment_size; ++i)
    {
        comment.Push(i < comment_prefix_size ? (uint8_t)comment_prefix[i] : (uint8_t)'x');
    }

    comment.Push(1); // Vorbis framing bit.

    dmArray<uint8_t> last_segments;
    last_segments.SetCapacity(255);
    const uint32_t tail_size = comment.Size() - full_pages * full_page_body;
    PushPacketLacing(last_segments, tail_size);
    if (last_segments.Size() + old_segment_count - first_packet_segment_count > 255)
    {
        return false;
    }

    last_segments.PushArray(old_segments + first_packet_segment_count, old_segment_count - first_packet_segment_count);

    out.SetCapacity(src_size + comment.Size() + (full_pages + 1) * (27 + 255));
    out.SetSize(0);
    out.PushArray(src, page_offset);
    for (uint32_t i = 0; i <= full_pages; ++i)
    {
        uint32_t offset = out.Size();
        out.PushArray(src + page_offset, 27);
        out[offset + 5] |= i ? 1 : 0; // Continuation flag.
        WriteLE32(out.Begin() + offset + 18, ReadLE32(src + page_offset + 18) + i);
        WriteLE32(out.Begin() + offset + 22, 0);
        if (i == full_pages)
        {
            out[offset + 26] = (uint8_t)last_segments.Size();
            out.PushArray(last_segments.Begin(), last_segments.Size());
            out.PushArray(comment.Begin() + i * full_page_body, tail_size);
            out.PushArray(src + comment_end, old_body_size - first_packet_size);
        }
        else
        {
            memset(out.Begin() + offset + 6, 0xff, 8); // No packet ends on this page.
            out[offset + 26] = 255;
            out.SetSize(out.Size() + 255);
            memset(out.End() - 255, 255, 255);
            out.PushArray(comment.Begin() + i * full_page_body, full_page_body);
        }

        WriteLE32(out.Begin() + offset + 22, OggCrc(out.Begin() + offset, out.Size() - offset));
    }

    uint32_t audio_offset = out.Size();
    out.PushArray(src + page_offset + old_page_size, src_size - page_offset - old_page_size);
    while (full_pages && audio_offset < out.Size())
    {
        uint32_t relative_offset, page_size;
        uint8_t* page = out.Begin() + audio_offset;
        if (!GetOggPage(page, out.Size() - audio_offset, 0, &relative_offset, &page_size))
        {
            return false;
        }

        WriteLE32(page + 18, ReadLE32(page + 18) + full_pages);
        WriteLE32(page + 22, 0);
        WriteLE32(page + 22, OggCrc(page, page_size));
        audio_offset += page_size;
    }
    return true;
}

// Expands the fixture's metadata so streaming can stall while skipping OpusTags,
// without changing the encoded audio used for the sample comparisons.
static bool MakeOpusWithLargeTags(const uint8_t* src, uint32_t src_size, dmArray<uint8_t>& out)
{
    uint32_t page_offset;
    uint32_t old_page_size;
    if (!GetOggPage(src, src_size, 1, &page_offset, &old_page_size))
    {
        return false;
    }

    // Replace the tags page with a valid comment packet larger than the decoder's
    // initial 16 KiB read. Keep the original audio pages and stream serial.
    const uint32_t comment_size = 20 * 1024;
    dmArray<uint8_t> packet;
    packet.SetCapacity(24 + comment_size);
    packet.PushArray((const uint8_t*)"OpusTags", 8);
    // OpusTags stores a length-prefixed vendor string, then a comment count
    // followed by length-prefixed comments. One large TITLE is enough here.
    PushLE32(packet, 4);
    packet.PushArray((const uint8_t*)"test", 4);
    PushLE32(packet, 1);
    PushLE32(packet, comment_size);
    packet.PushArray((const uint8_t*)"TITLE=", 6);
    for (uint32_t i = 6; i < comment_size; ++i)
    {
        packet.Push('x');
    }

    dmArray<uint8_t> segments;
    segments.SetCapacity(255);
    PushPacketLacing(segments, packet.Size());
    uint32_t new_page_size = 27 + segments.Size() + packet.Size();
    out.SetCapacity(src_size - old_page_size + new_page_size);
    // Reuse the page header, but rebuild its lacing table (packet segment sizes)
    // and checksum for the larger body. The checksum field must be zero for CRC calculation.
    out.PushArray(src, page_offset + 27);
    WriteLE32(out.Begin() + page_offset + 22, 0);
    out[page_offset + 26] = (uint8_t)segments.Size();
    out.PushArray(segments.Begin(), segments.Size());
    out.PushArray(packet.Begin(), packet.Size());
    WriteLE32(out.Begin() + page_offset + 22, OggCrc(out.Begin() + page_offset, new_page_size));
    out.PushArray(src + page_offset + old_page_size, src_size - page_offset - old_page_size);
    return true;
}

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_IOS)
extern "C" int dmSoundTestAVAudioReconfigureHandlesEngineStoppedAfterRestart();
#endif
#if defined(DM_PLATFORM_IOS)
extern "C" int dmSoundTestConfigureIOSAudioSessionForPlayback();
#endif

struct TestParams
{
    typedef dmSound::SoundDataType SoundDataType;

    const char* m_DeviceName;
    void*       m_Sound;
    SoundDataType m_Type;
    uint32_t    m_SoundSize;
    uint32_t    m_FrameCount;
    uint32_t    m_Channels;
    uint32_t    m_ToneRate;
    uint32_t    m_MixRate;
    uint32_t    m_BufferFrameCount; // For the sound device
    float       m_Pan;
    float       m_Speed;
    uint8_t     m_Loopcount;

    TestParams(const char* device_name, void* sound, uint32_t sound_size, SoundDataType type,
                uint32_t tone_rate, uint32_t mix_rate, uint32_t frame_count, uint32_t buffer_frame_count, uint32_t channels)
    : m_Pan(0.0f)
    , m_Speed(1.0f)
    , m_Loopcount(0)
    {
        m_DeviceName = device_name;
        m_Sound = sound;
        m_SoundSize = sound_size;
        m_Type = type;
        m_FrameCount = frame_count;
        m_Channels = channels;
        m_ToneRate = tone_rate;
        m_MixRate = mix_rate;
        m_BufferFrameCount = buffer_frame_count;
    }

    TestParams(const char* device_name, void* sound, uint32_t sound_size, SoundDataType type, uint32_t tone_rate, uint32_t mix_rate,
                uint32_t frame_count, uint32_t buffer_frame_count, float pan, float speed)
    : m_Pan(pan)
    , m_Speed(speed)
    {
        m_DeviceName = device_name;
        m_Sound = sound;
        m_SoundSize = sound_size;
        m_Type = type;
        m_FrameCount = frame_count;
        m_Channels = 0;
        m_ToneRate = tone_rate;
        m_MixRate = mix_rate;
        m_BufferFrameCount = buffer_frame_count;
    }

    TestParams(const char* device_name, void* sound, uint32_t sound_size, SoundDataType type, uint32_t tone_rate, uint32_t mix_rate,
                uint32_t frame_count, uint32_t buffer_frame_count, float pan, float speed, uint32_t loopcount)
    : m_Pan(pan)
    , m_Speed(speed)
    , m_Loopcount(loopcount)
    {
        m_DeviceName = device_name;
        m_Sound = sound;
        m_SoundSize = sound_size;
        m_Type = type;
        m_FrameCount = frame_count;
        m_Channels = 0;
        m_ToneRate = tone_rate;
        m_MixRate = mix_rate;
        m_BufferFrameCount = buffer_frame_count;
    }

    float LengthInSeconds() const
    {
        if (!m_MixRate)
            return 0.0f;

        return (m_FrameCount / (float)m_MixRate) * m_Speed;
    }
};

static float SoundTestPlaybackDuration(const TestParams& params, float fallback_duration)
{
    float length = params.LengthInSeconds();
    if (length <= 0.0f)
        return fallback_duration;
    return length;
}

struct TestParams2
{
    typedef dmSound::SoundDataType SoundDataType;

    const char* m_DeviceName;

    void*       m_Sound1;
    uint32_t    m_SoundSize1;
    SoundDataType m_Type1;
    uint32_t    m_ToneRate1;
    uint32_t    m_MixRate1;
    uint32_t    m_FrameCount1;
    float       m_Gain1;
    bool        m_Ramp1;

    void*       m_Sound2;
    uint32_t    m_SoundSize2;
    SoundDataType m_Type2;
    uint32_t    m_ToneRate2;
    uint32_t    m_MixRate2;
    uint32_t    m_FrameCount2;
    float       m_Gain2;
    bool        m_Ramp2;

    uint32_t    m_BufferFrameCount; // For the sound device
    bool        m_UseThread;

    TestParams2(const char* device_name,
                void* sound1, uint32_t sound_size1, SoundDataType type1, uint32_t tone_rate1, uint32_t mix_rate1, uint32_t frame_count1, float gain1, bool ramp1,
                void* sound2, uint32_t sound_size2, SoundDataType type2, uint32_t tone_rate2, uint32_t mix_rate2, uint32_t frame_count2, float gain2, bool ramp2,
                uint32_t buffer_frame_count, bool use_thread)
    {
        m_DeviceName = device_name;

        m_Sound1 = sound1;
        m_SoundSize1 = sound_size1;
        m_Type1 = type1;
        m_FrameCount1 = frame_count1;
        m_ToneRate1 = tone_rate1;
        m_MixRate1 = mix_rate1;
        m_Gain1 = gain1;
        m_Ramp1 = ramp1;

        m_Sound2 = sound2;
        m_SoundSize2 = sound_size2;
        m_Type2 = type2;
        m_FrameCount2 = frame_count2;
        m_ToneRate2 = tone_rate2;
        m_MixRate2 = mix_rate2;
        m_Gain2 = gain2;
        m_Ramp2 = ramp2;

        m_BufferFrameCount = buffer_frame_count;
        m_UseThread = use_thread;
    }
};

#define MAX_BUFFERS 32
#define MAX_SOURCES 16

class dmSoundTest : public jc_test_params_class<TestParams>
{
public:
    const char* m_DeviceName;

    dmSoundTest() {
        m_DeviceName = GetParam().m_DeviceName;
    }

    void SetUp() override
    {
        dmSound::InitializeParams params;
        params.m_MaxBuffers = MAX_BUFFERS;
        params.m_MaxSources = MAX_SOURCES;
        params.m_OutputDevice = m_DeviceName;
        params.m_FrameCount = GetParam().m_BufferFrameCount;
        params.m_UseThread = false;

        dmSound::Result r = dmSound::Initialize(0, &params);
        ASSERT_EQ(dmSound::RESULT_OK, r);
#if defined(DM_PLATFORM_IOS)
        if (strcmp(m_DeviceName, "default") == 0)
        {
            ASSERT_EQ(0, dmSoundTestConfigureIOSAudioSessionForPlayback());
        }
#endif
    }

    void TearDown() override
    {
        dmTime::Sleep(10000); // waiting for sounds to finish playing (to make it less choppy)
        dmSound::Result r = dmSound::Finalize();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    }
};

class dmSoundTest2 : public jc_test_params_class<TestParams2>
{
public:
    const char* m_DeviceName;

    dmSoundTest2() {
        m_DeviceName = GetParam().m_DeviceName;
    }

    void SetUp() override
    {
        dmSound::InitializeParams params;
        params.m_MaxBuffers = MAX_BUFFERS;
        params.m_MaxSources = MAX_SOURCES;
        params.m_OutputDevice = m_DeviceName;
        params.m_FrameCount = GetParam().m_BufferFrameCount;
        params.m_UseThread = GetParam().m_UseThread;

        dmSound::Result r = dmSound::Initialize(0, &params);
        ASSERT_EQ(dmSound::RESULT_OK, r);
    }

    void TearDown() override
    {
        dmSound::Result r = dmSound::Finalize();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    }
};

class dmSoundVerifyTest : public dmSoundTest
{
};

class dmSoundVerifyWavTest : public dmSoundTest
{
};

class dmSoundVerifyOggTest : public dmSoundTest
{
};

class dmSoundVerifyOpusTest : public dmSoundTest
{
};

class dmSoundVerifyAdpcmTest : public dmSoundTest
{
};

class dmSoundTestPlayTest : public dmSoundTest
{
};

class dmSoundTestPlaySpeedTest : public dmSoundTest
{
};

class dmSoundTestSpeedTest : public dmSoundTest
{
};

class dmSoundTestGroupRampTest : public dmSoundTest
{
};

class dmSoundTestLoopingTest :  public dmSoundTest
{
};

class dmSoundMixerTest : public dmSoundTest2
{
};

// Some arbitrary process "time" for loopback-device buffers
#define LOOPBACK_DEVICE_PROCESS_TIME (4)

struct LoopbackBuffer
{
    dmArray<int16_t> m_Buffer;
    uint64_t m_Queued;

    LoopbackBuffer(uint32_t capacity, uint64_t queued) {
        m_Buffer.SetCapacity(capacity * 2);
        m_Queued = queued;
    }
};

struct LoopbackDevice
{
    dmArray<LoopbackBuffer*> m_Buffers;
    dmArray<int16_t> m_AllOutput;
    uint32_t         m_TotalBuffersQueued;
    int              m_Time; // read cursor (frames)
    int              m_QueueTime; // write cursor (frames)
    int              m_NumWrites;
    uint32_t         m_DeviceFrameCount;
    dmMutex::HMutex  m_Mutex;

    LoopbackDevice()
    {
#if defined(DM_HAS_THREADS)
        m_Mutex = dmMutex::New();
#else
        m_Mutex = 0;
#endif
    }

    ~LoopbackDevice()
    {
        if (m_Mutex)
            dmMutex::Delete(m_Mutex);
    }
};


LoopbackDevice *g_LoopbackDevice = 0;
static bool g_LoopbackFailOpen = false;

static dmSound::Result DeviceLoopbackOpen(const dmSound::OpenDeviceParams* params, dmSound::HDevice* device)
{
    if (g_LoopbackFailOpen)
    {
        return dmSound::RESULT_INIT_ERROR;
    }

    LoopbackDevice* d = new LoopbackDevice;

    d->m_DeviceFrameCount = params->m_FrameCount;

    // to avoid making big spammy requests and getting huge chunks all at the same time
    // set up the buffers as if we have been playing continuously already. first call
    // will only ask for one buffer and there will be no bursts
    //
    // 0 1 2 3 4 5
    //             ^
    //             +- time & queue time starts here
    //
    d->m_Buffers.SetCapacity(params->m_BufferCount);
    for (uint32_t i = 0; i < params->m_BufferCount; ++i) {
        d->m_Buffers.Push(new LoopbackBuffer(d->m_DeviceFrameCount, i));
    }

    d->m_TotalBuffersQueued = 0;
    d->m_Time = params->m_BufferCount;
    d->m_QueueTime = params->m_BufferCount;
    d->m_NumWrites = 0;

    *device = d;
    g_LoopbackDevice = d;
    return dmSound::RESULT_OK;
}

static void DeviceLoopbackClose(dmSound::HDevice device)
{
    LoopbackDevice* d = (LoopbackDevice*) device;
    for (uint32_t i = 0; i < d->m_Buffers.Size(); ++i) {
        delete d->m_Buffers[i];
    }

    delete (LoopbackDevice*) device;
    g_LoopbackDevice = 0;
}

static dmSound::Result DeviceLoopbackQueue(dmSound::HDevice device, const void* _samples, uint32_t sample_count)
{
    const int16_t* samples = (const int16_t*)_samples;

    LoopbackDevice* loopback = (LoopbackDevice*) device;

    DM_MUTEX_OPTIONAL_SCOPED_LOCK(loopback->m_Mutex);

    loopback->m_NumWrites++;

    loopback->m_TotalBuffersQueued++;
    if (loopback->m_AllOutput.Remaining() < sample_count * 2) {
        loopback->m_AllOutput.OffsetCapacity(sample_count * 2);
    }
    loopback->m_AllOutput.PushArray(samples, sample_count * 2);

    LoopbackBuffer* b = 0;
    for (uint32_t i = 0; i < loopback->m_Buffers.Size(); ++i) {
        if ((uint64_t)loopback->m_Time < loopback->m_Buffers[i]->m_Queued)
            continue;
        if (loopback->m_Time - loopback->m_Buffers[i]->m_Queued > LOOPBACK_DEVICE_PROCESS_TIME) {
            b = loopback->m_Buffers[i];
            break;
        }
    }

    loopback->m_QueueTime += LOOPBACK_DEVICE_PROCESS_TIME;

    b->m_Queued = loopback->m_QueueTime;
    b->m_Buffer.SetSize(0);
    b->m_Buffer.PushArray(samples, sample_count * 2);

    return dmSound::RESULT_OK;
}

static uint32_t DeviceLoopbackFreeBufferSlots(dmSound::HDevice device)
{
    LoopbackDevice* loopback = (LoopbackDevice*) device;

    DM_MUTEX_OPTIONAL_SCOPED_LOCK(loopback->m_Mutex);

    uint32_t n = 0;
    for (uint32_t i = 0; i < loopback->m_Buffers.Size(); ++i) {
        if ((uint64_t)loopback->m_Time < loopback->m_Buffers[i]->m_Queued)
            continue;
        uint64_t diff = loopback->m_Time - loopback->m_Buffers[i]->m_Queued;
        if (diff > LOOPBACK_DEVICE_PROCESS_TIME) {
            ++n;
        }
    }

    loopback->m_Time++;
    return n;
}

static void DeviceLoopbackDeviceInfo(dmSound::HDevice device, dmSound::DeviceInfo* info)
{
    LoopbackDevice* loopback = (LoopbackDevice*) device;
    info->m_MixRate = 44100;
    info->m_FrameCount = loopback->m_DeviceFrameCount;
}

static void DeviceLoopbackRestart(dmSound::HDevice device)
{

}

static void DeviceLoopbackStop(dmSound::HDevice device)
{

}

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundTestLoopingTest, Loopcount)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("tone: %d, rate: %d, frames: %d\n", params.m_ToneRate, params.m_MixRate, params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    int8_t loopcount = 5;
    r = dmSound::SetLooping(instance, 1, loopcount);
    ASSERT_EQ(dmSound::RESULT_OK, r);


    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    printf("Playing: %d\n", dmSound::IsPlaying(instance));

    do {
        r = dmSound::Update();
    } while (dmSound::IsPlaying(instance));
    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    uint32_t sound_frames = params.m_FrameCount * (loopcount + 1);      // +1 -> note that the count specifies how often we execute the loop point. The last loop will result in one more playback!
    uint32_t blkend_frame = g_LoopbackDevice->m_DeviceFrameCount * g_LoopbackDevice->m_NumWrites;
    uint32_t blkbeg_frame = blkend_frame - g_LoopbackDevice->m_DeviceFrameCount;
    ASSERT_TRUE(blkbeg_frame <= sound_frames && sound_frames <= blkend_frame);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_looping_test[] = {
    TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,
            MONO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            2.0f)
};
INSTANTIATE_TEST_CASE_P(dmSoundTestLoopingTest, dmSoundTestLoopingTest, jc_test_values_in(params_looping_test));
#endif

// gain to scale conversion
static float GainToScale(float gain)
{
    float scale;
    dmSound::GetScaleFromGain(gain, &scale);
    return scale;
}

// Generate sine wave per given parameters and resample it as needed to mimic runtimes signal path for generated test waves
static double GenAndMixTone(uint64_t pos, float tone_frq, float sample_rate, float mix_rate, int num_frames, bool ramp_active, float scale)
{
    static_assert(_pfb_num_phases == 1 << 11, "PFB header does not readily offer this constant - update needed (see below)!");

    int index = (int)(pos >> dmSound::RESAMPLE_FRACTION_BITS);

    double a;
    // only generate data inside samples range (assumes no looping)
    if (index < num_frames) {
        if (mix_rate != sample_rate) {
            int frac = (int)(pos >> (dmSound::RESAMPLE_FRACTION_BITS - 11)) & (_pfb_num_phases - 1);
            int32_t ti = _pfb_num_taps * frac;
            const int32_t js = -(_pfb_num_taps / 2 - 1);
            const int32_t je = _pfb_num_taps / 2;
            // Polyphase FIR
            a = 0.0;
            for (int32_t j = js; j <= je; j++, ti++) {
                // add only if we are past the start (assumes zeroes in history buffer)
                int32_t idx = index + j;
                if (idx >= 0) {
                    // Clamp index at end of sample data (assumes samples at the end get repeated as needed for resampling)
                    idx = dmMath::Min(idx, num_frames - 1);
                    float ramp = ramp_active ? ((num_frames - 1) - idx) / (float) num_frames : 1.0f;
                    double t = ramp * 0.8 * 32768.0 * sin((idx * 2.0 * M_PI * tone_frq) / sample_rate);
                    a += t * _pfb[ti];
                }
            }
            a *= scale;
        }
        else {
            // 1:1
            float ramp = ramp_active ? ((num_frames - 1) - index) / (float) num_frames : 1.0f;
            a = scale * ramp * 0.8 * 32768.0 * sin((index * 2.0 * M_PI * tone_frq) / sample_rate);
        }
    }
    else {
        a = 0.0;
    }
    return a;
}

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundVerifyTest, Mix)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("tone: %d, rate: %d, frames: %d\n", params.m_ToneRate, params.m_MixRate, params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_PAN, dmVMath::Vector4(params.m_Pan,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    printf("Playing: %d\n", dmSound::IsPlaying(instance));

    do {
        r = dmSound::Update();
    } while (dmSound::IsPlaying(instance));
    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    const uint32_t frame_count = params.m_FrameCount;
    const float mix_rate = params.m_MixRate;

    const double f = 44100.0;
    const int n = (int)(frame_count * (f / mix_rate));
    const double level = 1.0f;

    ASSERT_GE(g_LoopbackDevice->m_AllOutput.Size(), n * 2U);

    // We need to check that the panning works as intended.
    // Instead of checking the panning cintinuously, we check the -1 (left), 1 (right) and 0 (center)
    // Note: currently center panning introduces ~3dB loss of signal (see dmSound::GetPanScale())

    // map [-1,1] to [0,1] for use with
    float pan_01 = dmMath::Max(-1.0f, dmMath::Min(1.0f, params.m_Pan));
    pan_01 = (pan_01 + 1.0f) * 0.5f;

    float ls, rs;
    dmSound::GetPanScale(pan_01, &ls, &rs);
    uint64_t delta = (uint64_t)(mix_rate * (1UL << dmSound::RESAMPLE_FRACTION_BITS) / f);
    uint64_t pos = 0;
    for (int32_t i = 0; i < n - 1; i++) {

        double a = GenAndMixTone(pos, params.m_ToneRate, mix_rate, f, frame_count, false, level);
        pos += delta;

        int16_t as = (int16_t)dmMath::Clamp(a, -32768.0, 32767.0);
        int16_t aleft = as * ls;
        int16_t aright = as * rs;

        ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i], aleft, 27);
        ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i + 1], aright, 27);
    }

    ASSERT_EQ(0u, g_LoopbackDevice->m_AllOutput.Size() % 2);
    for (uint32_t i = 2 * n; i < g_LoopbackDevice->m_AllOutput.Size() / 2; ++i) {
        ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[2 * i]);
        ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[2 * i + 1]);
    }

    float rms_left, rms_right;
    dmSound::GetGroupRMS(dmHashString64("master"), params.m_BufferFrameCount / f, &rms_left, &rms_right);
    dmSound::GetGroupRMS(dmHashString64("master"), params.m_BufferFrameCount / f, &rms_left, &rms_right);
    // Theoretical RMS for a sin-function with amplitude a is a / sqrt(2)
    ASSERT_NEAR(0.8f / sqrtf(2.0f) * level * ls, rms_left, 0.02f);
    ASSERT_NEAR(0.8f / sqrtf(2.0f) * level * rs, rms_right, 0.02f);

    float peak_left, peak_right;
    dmSound::GetGroupPeak(dmHashString64("master"), params.m_BufferFrameCount / f, &peak_left, &peak_right);
    dmSound::GetGroupPeak(dmHashString64("master"), params.m_BufferFrameCount / f, &peak_left, &peak_right);
    ASSERT_NEAR(0.8f* level * ls, peak_left, 0.01f);
    ASSERT_NEAR(0.8f* level * rs, peak_right, 0.01f);

    int expected_queued = (frame_count * (int)f) / ((int) mix_rate * params.m_BufferFrameCount)
                            + dmMath::Min(1U, (frame_count * (int)f) % ((int) mix_rate * params.m_BufferFrameCount));
    ASSERT_EQ(g_LoopbackDevice->m_TotalBuffersQueued, (uint32_t)expected_queued);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}
#endif

TEST_P(dmSoundVerifyTest, EarlyBailOnNoSoundInstances)
{
    ASSERT_EQ(dmSound::RESULT_NOTHING_TO_PLAY, dmSound::Update());
}

TEST_P(dmSoundVerifyTest, NoEarlyBailOnSoundInstances)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);
    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_verify_test[] = {
TestParams("loopback",
            MONO_TONE_440_22050_44100_WAV,
            MONO_TONE_440_22050_44100_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            22050,
            44100,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_440_32000_64000_WAV,
            MONO_TONE_440_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_440_44000_88000_WAV,
            MONO_TONE_440_44000_88000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44000,
            88000,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,
            MONO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_2000_22050_44100_WAV,
            MONO_TONE_2000_22050_44100_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            22050,
            44100,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_2000_32000_64000_WAV,
            MONO_TONE_2000_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            32000,
            64000,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_2000_44000_88000_WAV,
            MONO_TONE_2000_44000_88000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            44000,
            88000,
            1056,
            1),
TestParams("loopback",
            MONO_TONE_2000_44100_88200_WAV,
            MONO_TONE_2000_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            44100,
            88200,
            1056,
            1),
TestParams("loopback",
            STEREO_TONE_440_22050_44100_WAV,
            STEREO_TONE_440_22050_44100_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            22050,
            44100,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_440_32000_64000_WAV,
            STEREO_TONE_440_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_440_44000_88000_WAV,
            STEREO_TONE_440_44000_88000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44000,
            88000,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_440_44100_88200_WAV,
            STEREO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_2000_22050_44100_WAV,
            STEREO_TONE_2000_22050_44100_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            22050,
            44100,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_2000_32000_64000_WAV,
            STEREO_TONE_2000_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            32000,
            64000,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_2000_44000_88000_WAV,
            STEREO_TONE_2000_44000_88000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            44000,
            88000,
            1056,
            2),
TestParams("loopback",
            STEREO_TONE_2000_44100_88200_WAV,
            STEREO_TONE_2000_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            2000,
            44100,
            88200,
            1056,
            2)
};

INSTANTIATE_TEST_CASE_P(dmSoundVerifyTest, dmSoundVerifyTest, jc_test_values_in(params_verify_test));

// We also want to test the panning outputs correctly
const TestParams params_verify_test_pan[] = {
    TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,
            MONO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            1056,
            -1.0f,
            1.0f),
    TestParams("loopback",
            STEREO_TONE_440_44100_88200_WAV,
            STEREO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            1056,
            1.0f,
            1.0f)
};

INSTANTIATE_TEST_CASE_P(dmSoundVerifyTestPan, dmSoundVerifyTest, jc_test_values_in(params_verify_test_pan));

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundTestGroupRampTest, GroupRamp)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("tone: %d, rate: %d, frames: %d\n", params.m_ToneRate, params.m_MixRate, params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    const uint32_t frame_count = params.m_FrameCount;
    const float mix_rate = params.m_MixRate;
    const int expected_frames = (frame_count * 44100) / (int) mix_rate;

    int prev_frames = g_LoopbackDevice->m_AllOutput.Size() / 2;
    float prev_g = 1.0f;
    do {
        int frames = g_LoopbackDevice->m_AllOutput.Size() / 2;
        float t = (float) (frames) / (float) (params.m_FrameCount);
        float g = 1.0f - t;
        dmSound::SetGroupGain(dmHashString64("master"), g);
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);

        g = GainToScale(g);

        frames = g_LoopbackDevice->m_AllOutput.Size() / 2;
        if (frames != prev_frames || frames == 0)
        {
            for (int i = prev_frames; i < dmMath::Min(expected_frames, frames); i++) {
                int16_t actual = g_LoopbackDevice->m_AllOutput[2 * i];
                float mix = (i - prev_frames) / (float) (frames - prev_frames);
                float expectedf = (32768.0f * 0.8f * ((1.0f - mix) * prev_g + g * mix));
                int16_t expected = (int16_t) expectedf ;
                ASSERT_NEAR(expected * 0.707107f, actual, 2U);      // 0.707... due to mono sample being panned to center
            }
            prev_g = g;
        }

        prev_frames = frames;
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_group_ramp_test[] = {
    TestParams("loopback",
        MONO_DC_44100_88200_WAV,
        MONO_DC_44100_88200_WAV_SIZE,
        dmSound::SOUND_DATA_TYPE_WAV,
        0,
        44100,
        88200,
        2048,
        1)
};
INSTANTIATE_TEST_CASE_P(dmSoundTestGroupRampTest, dmSoundTestGroupRampTest, jc_test_values_in(params_group_ramp_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundTestSpeedTest, Speed)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    // printf("tone: %d, rate: %d, frames: %d, speed: %f\n", params.m_ToneRate, params.m_MixRate, params.m_FrameCount, params.m_Speed);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);


    float mix_rate = params.m_MixRate / 44100.0f;
    uint32_t buffer_count = params.m_BufferFrameCount * params.m_Speed;
    int expected_count = params.m_FrameCount / buffer_count;
    expected_count /= mix_rate;

    if ((expected_count * buffer_count) < params.m_FrameCount)
        expected_count++;

    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        ASSERT_LT(g_LoopbackDevice->m_NumWrites, 500); // probably will never end

        int64_t pos_1 = dmSound::GetInternalPos(instance);
        int64_t pos_2 = dmSound::GetInternalPos(muted_instance);
        (void)pos_1;
        (void)pos_2;
    } while (dmSound::IsPlaying(instance));

    // The loop back device will have time to write out another output buffer while the
    // sound is finishing up
    expected_count++;

    ASSERT_NEAR((float)expected_count, (float)g_LoopbackDevice->m_NumWrites, 1.0f);

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_speed_test[] = {
    TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,
            MONO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            2.0f),
    TestParams("loopback",
            MONO_TONE_440_32000_64000_WAV,
            MONO_TONE_440_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            2.0f),
    TestParams("loopback",
            STEREO_TONE_440_32000_64000_WAV,
            STEREO_TONE_440_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            2.0f),
    TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,
            MONO_TONE_440_44100_88200_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            0.5f),
    TestParams("loopback",
            STEREO_TONE_440_32000_64000_WAV,
            STEREO_TONE_440_32000_64000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            0.5f),
    TestParams("loopback",
            MONO_TONE_440_44100_88200_WAV,      // sound
            MONO_TONE_440_44100_88200_WAV_SIZE, // uint32_t sound_size
            dmSound::SOUND_DATA_TYPE_WAV,       // SoundDataType type
            440,                                // uint32_t tone_rate
            44100,                              // uint32_t mix_rate
            88200,                              // uint32_t frame_count
            1999,                               // uint32_t buffer_frame_count
            0.0f,                               // float pan
            3.999909297f),                      // float speed - this strange number will result in having remainder frames at the end of mixing
};
INSTANTIATE_TEST_CASE_P(dmSoundTestSpeedTest, dmSoundTestSpeedTest, jc_test_values_in(params_speed_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundVerifyOggTest, Mix)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("verifying ogg mix: frames: %d\n", params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

TEST_P(dmSoundVerifyOggTest, Kill)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    int tick = 0;
    int killTick = 16;
    int killed = 0;
    printf("verifying ogg kill: frames: %d killing on: %d\n", params.m_FrameCount, killTick);

    dmSound::HSoundInstance instanceA = 0;
    dmSound::HSoundInstance instanceB = 0;
    r = dmSound::NewSoundInstance(sd, &instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceA);

    r = dmSound::NewSoundInstance(sd, &instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceB);

    r = dmSound::Play(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::Play(instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);


    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        if (0 == killed && ++tick == killTick) {
            r =  dmSound::Stop(instanceB);
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::DeleteSoundInstance(instanceB);
            killed = 1;
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
        }
    } while (dmSound::IsPlaying(instanceA));

    if (0 == killed) {
        r = dmSound::DeleteSoundInstance(instanceB);
    }
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundInstance(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the Skip function skips the correct number of samples
TEST_P(dmSoundVerifyOggTest, SkipSync)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);

        int64_t pos_1 = dmSound::GetInternalPos(instance);
        int64_t pos_2 = dmSound::GetInternalPos(muted_instance);
        ASSERT_EQ(pos_1, pos_2); // If these numbers differ, then the Skip function isn't working correctly
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the ref counted for HSoundData works correct
TEST_P(dmSoundVerifyOggTest, SoundDataRefCount)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    ASSERT_EQ(dmSound::GetRefCount(sd), 3);
    dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::GetRefCount(sd), 2);

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 0);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_verify_ogg_test[] = {TestParams("loopback",
                                            MONO_RESAMPLE_FRAMECOUNT_16000_OGG,
                                            MONO_RESAMPLE_FRAMECOUNT_16000_OGG_SIZE,
                                            dmSound::SOUND_DATA_TYPE_OGG_VORBIS,
                                            2000,
                                            44100,
                                            35200,
                                            2048,
                                            1)};
INSTANTIATE_TEST_CASE_P(dmSoundVerifyOggTest, dmSoundVerifyOggTest, jc_test_values_in(params_verify_ogg_test));
#endif

struct StreamingVorbisTestData
{
    const uint8_t* m_Bytes;
    uint32_t       m_Size;
    uint32_t       m_Available;
};

static dmSound::Result ReadStreamingVorbis(void* context, uint32_t offset, uint32_t size, void* out, uint32_t* read)
{
    StreamingVorbisTestData* data = (StreamingVorbisTestData*)context;
    *read = 0;
    if (offset >= data->m_Size)
    {
        return dmSound::RESULT_END_OF_STREAM;
    }

    if (offset >= data->m_Available)
    {
        return dmSound::RESULT_NO_DATA;
    }

    *read = dmMath::Min(137U, dmMath::Min(size, data->m_Available - offset));
    memcpy(out, data->m_Bytes + offset, *read);
    return *read == size ? dmSound::RESULT_OK : dmSound::RESULT_PARTIAL_DATA;
}

static dmSound::Result ReadPartialVorbis(void* context, uint32_t offset, uint32_t size, void* out, uint32_t* read)
{
    dmSound::Result result = ReadStreamingVorbis(context, offset, size, out, read);
    return result == dmSound::RESULT_NO_DATA ? dmSound::RESULT_PARTIAL_DATA : result;
}

// A voice can start before its identification or setup page arrives and resume on a later update.
TEST(SoundDecoder, VorbisStartupWaitsForHeaders)
{
    dmArray<uint8_t> ogg;
    ASSERT_TRUE(MakeOggWithLargeVorbisComment(LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, 0, ogg));
    StreamingVorbisTestData input = { ogg.Begin(), ogg.Size(), 0 };
    dmSound::InitializeParams params;
#if !defined(DM_TEST_SOUND_USE_OPENAL)
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 32;
#endif
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::HSoundData data;
    dmSound::HSoundInstance instance;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadPartialVorbis, &input, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
#if !defined(DM_TEST_SOUND_USE_OPENAL)
    dmSound::HSoundInstance other;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &other));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartFrame(other, 22050));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartTime(instance, 0.5f));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(other));
#endif
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
    input.m_Available = 16 * 1024;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    ASSERT_TRUE(dmSound::IsPlaying(instance));
    ASSERT_EQ(0, dmSound::GetInternalPos(instance));
    input.m_Available = input.m_Size;
    int64_t skipped = 0;
    for (uint32_t i = 0; i < 64 && skipped == 0; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
        skipped = dmSound::GetInternalPos(instance);
#if !defined(DM_TEST_SOUND_USE_OPENAL)
        skipped += dmSound::GetInternalPos(other);
#endif
    }

    ASSERT_GT(skipped, 0);
#if !defined(DM_TEST_SOUND_USE_OPENAL)
    ASSERT_LE(skipped, 512 * params.m_FrameCount);
    for (uint32_t i = 0; i < g_LoopbackDevice->m_AllOutput.Size(); ++i)
    {
        ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[i]);
    }

    for (uint32_t i = 0; i < 512 && (dmSound::GetInternalPos(instance) <= 22050 || dmSound::GetInternalPos(other) <= 22050); ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    }

    ASSERT_GT(dmSound::GetInternalPos(instance), 22050);
    ASSERT_GT(dmSound::GetInternalPos(other), 22050);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(other));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(other));
#endif
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

#if !defined(DM_TEST_SOUND_USE_OPENAL)
// Cold voices share the startup budget while a voice with cached headers can play immediately.
TEST(SoundDecoder, VorbisSpreadsDeferredHeadersAcrossBuffers)
{
    dmSound::InitializeParams params;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 32;
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    StreamingVorbisTestData input = { LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, 0 };
    dmSound::HSoundData data;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadStreamingVorbis, &input, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    const uint32_t voice_count = 4;
    dmSound::HSoundInstance voices[voice_count];
    for (uint32_t i = 0; i < voice_count; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &voices[i]));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(voices[i]));
    }

    input.m_Available = input.m_Size;
    dmSound::HSoundInstance ready;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &ready));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(ready));

    uint32_t started = 0;
    for (uint32_t update = 0; update < 128 && started < voice_count; ++update)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
        uint32_t previous = started;
        started = 0;
        for (uint32_t i = 0; i < voice_count; ++i)
        {
            started += dmSound::GetInternalPos(voices[i]) > 0;
        }

        ASSERT_LE(started - previous, 1U);
        if (started)
        {
            ASSERT_GT(dmSound::GetInternalPos(ready), 0);
        }
    }

    ASSERT_EQ(voice_count, started);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(ready));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(ready));
    for (uint32_t i = 0; i < voice_count; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(voices[i]));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(voices[i]));
    }

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// A partial Ogg page must survive starvation. Compare both channels through EOS,
// then rewind and skip an uneven number of frames before resuming playback.
TEST(SoundDecoder, VorbisStreamingMatchesReference)
{
    dmArray<uint8_t> ogg;
    ASSERT_TRUE(MakeOggWithLargeVorbisComment(LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, 2, ogg));
    uint32_t page_offset, page_size;
    ASSERT_TRUE(GetOggPage(ogg.Begin(), ogg.Size(), 4, &page_offset, &page_size));
    StreamingVorbisTestData input = { ogg.Begin(), ogg.Size(), 16 * 1024 };

    dmSound::InitializeParams params;
    params.m_OutputDevice = "loopback";
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::HSoundData data;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadStreamingVorbis, &input, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    const dmSoundCodec::DecoderInfo* decoder = dmSoundCodec::FindBestDecoder(dmSoundCodec::FORMAT_VORBIS);
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, decoder);
    ASSERT_STREQ("VorbisDecoder", decoder->m_Name);
    dmSoundCodec::HDecodeStream stream;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));

    float left[257], right[257], ref_left[257], ref_right[257];
    char* out[] = { (char*)left, (char*)right };
    float* expected[] = { ref_left, ref_right };
    uint32_t bytes;
    dmSoundCodec::Info info;
    ASSERT_EQ(dmSoundCodec::RESULT_NO_DATA, decoder->m_GetStreamInfo(stream, &info));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, out, sizeof(left), &bytes));
    ASSERT_EQ(0U, bytes);
    // The remaining bytes are cached. Each continued comment page yields before the setup is opened.
    input.m_Available = page_offset + page_size / 2;
    ASSERT_EQ(dmSoundCodec::RESULT_NO_DATA, decoder->m_GetStreamInfo(stream, &info));
    ASSERT_EQ(dmSoundCodec::RESULT_NO_DATA, decoder->m_GetStreamInfo(stream, &info));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_GetStreamInfo(stream, &info));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, out, sizeof(left), &bytes));
    ASSERT_EQ(0U, bytes);
    ASSERT_EQ(0, decoder->m_GetInternalStreamPosition(stream));

    input.m_Available = input.m_Size;
    int error;
    stb_vorbis* reference = stb_vorbis_open_memory(ogg.Begin(), ogg.Size(), &error, 0);
    ASSERT_NE((stb_vorbis*)0, reference);
    uint32_t frames = 0;
    float max_error = 0;
    for (;;)
    {
        uint32_t count = (uint32_t)stb_vorbis_get_samples_float(reference, 2, expected, DM_ARRAY_SIZE(left));
        dmSoundCodec::Result result = decoder->m_DecodeStream(stream, out, sizeof(left), &bytes);
        ASSERT_EQ(count * sizeof(float), bytes);
        if (count == 0)
        {
            ASSERT_EQ(dmSoundCodec::RESULT_END_OF_STREAM, result);
            break;
        }

        ASSERT_EQ(dmSoundCodec::RESULT_OK, result);
        for (uint32_t i = 0; i < count; ++i)
        {
            max_error = dmMath::Max(max_error, dmMath::Abs(left[i] - ref_left[i] * 32767.0f));
            max_error = dmMath::Max(max_error, dmMath::Abs(right[i] - ref_right[i] * 32767.0f));
        }

        frames += count;
    }

    ASSERT_EQ(116307U, frames);
    ASSERT_EQ(frames, decoder->m_GetInternalStreamPosition(stream));
    ASSERT_LT(max_error, 0.5f);

    input.m_Available = 0;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_ResetStream(stream));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, 37 * sizeof(float), &bytes));
    ASSERT_EQ(0U, bytes);
    ASSERT_EQ(0, decoder->m_GetInternalStreamPosition(stream));
    // A cached rewind can return PCM on its first read without inserting silence at the loop.
    input.m_Available = input.m_Size;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, 37 * sizeof(float), &bytes));
    ASSERT_EQ(37 * sizeof(float), bytes);
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, out, sizeof(left), &bytes));
    ASSERT_EQ(sizeof(left), bytes);
    ASSERT_TRUE(stb_vorbis_seek(reference, 37));
    ASSERT_EQ(257, stb_vorbis_get_samples_float(reference, 2, expected, DM_ARRAY_SIZE(left)));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(left); ++i)
    {
        ASSERT_NEAR(ref_left[i] * 32767.0f, left[i], 0.5f);
        ASSERT_NEAR(ref_right[i] * 32767.0f, right[i], 0.5f);
    }

    stb_vorbis_close(reference);
    decoder->m_CloseStream(stream);

    // Even a fully cached callback stream yields while opening a continued comment.
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));
    ASSERT_EQ(dmSoundCodec::RESULT_NO_DATA, decoder->m_GetStreamInfo(stream, &info));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_GetStreamInfo(stream, &info));
    decoder->m_CloseStream(stream);

    // Discarded comment pages still have their original checksum verified.
    uint32_t comment_offset, comment_size;
    ASSERT_TRUE(GetOggPage(ogg.Begin(), ogg.Size(), 2, &comment_offset, &comment_size));
    ogg[comment_offset + comment_size - 1] ^= 1;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));
    ASSERT_EQ(dmSoundCodec::RESULT_DECODE_ERROR, decoder->m_GetStreamInfo(stream, &info));
    decoder->m_CloseStream(stream);
    ogg[comment_offset + comment_size - 1] ^= 1;

    // EOF while waiting for the rest of a header is a truncated stream.
    input.m_Available = 16 * 1024;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));
    ASSERT_EQ(dmSoundCodec::RESULT_NO_DATA, decoder->m_GetStreamInfo(stream, &info));
    input.m_Size = input.m_Available;
    ASSERT_EQ(dmSoundCodec::RESULT_INVALID_FORMAT, decoder->m_GetStreamInfo(stream, &info));
    decoder->m_CloseStream(stream);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// A chain can stall between streams and switch codebooks even when their identification headers match.
TEST(SoundDecoder, VorbisChainedStreams)
{
    dmArray<uint8_t> ogg;
    ogg.SetCapacity(CLICK_TRACK_OGG_SIZE + EXPLOSION_LOW_MONO_OGG_SIZE);
    ogg.PushArray(CLICK_TRACK_OGG, CLICK_TRACK_OGG_SIZE);
    ogg.PushArray(EXPLOSION_LOW_MONO_OGG, EXPLOSION_LOW_MONO_OGG_SIZE);
    uint8_t* second_page = ogg.Begin() + CLICK_TRACK_OGG_SIZE;
    uint32_t page_offset, page_size;
    ASSERT_TRUE(GetOggPage(second_page, EXPLOSION_LOW_MONO_OGG_SIZE, 0, &page_offset, &page_size));
    // These mono clips differ only in nominal bitrate in their 30-byte identification packets.
    uint8_t* identification = second_page + 27 + second_page[26];
    memcpy(identification, CLICK_TRACK_OGG + 27 + CLICK_TRACK_OGG[26], 30);
    WriteLE32(second_page + 22, 0);
    WriteLE32(second_page + 22, OggCrc(second_page, page_size));
    StreamingVorbisTestData input = { ogg.Begin(), ogg.Size(), CLICK_TRACK_OGG_SIZE + 100 };

    dmSound::InitializeParams params;
    params.m_OutputDevice = "loopback";
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::HSoundData data;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadStreamingVorbis, &input, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    const dmSoundCodec::DecoderInfo* decoder = dmSoundCodec::FindBestDecoder(dmSoundCodec::FORMAT_VORBIS);
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, decoder);
    dmSoundCodec::HDecodeStream stream;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));

    uint32_t bytes;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, UINT32_MAX, &bytes));
    ASSERT_EQ(176400U * sizeof(float), bytes);
    input.m_Available = input.m_Size;
    float samples[128], expected[128];
    char* out[] = { (char*)samples };
    float* reference_out[] = { expected };
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, out, sizeof(samples), &bytes));
    ASSERT_EQ(sizeof(samples), bytes);
    int error;
    stb_vorbis* reference = stb_vorbis_open_memory(EXPLOSION_LOW_MONO_OGG, EXPLOSION_LOW_MONO_OGG_SIZE, &error, 0);
    ASSERT_NE((stb_vorbis*)0, reference);
    ASSERT_EQ(128, stb_vorbis_get_samples_float(reference, 1, reference_out, DM_ARRAY_SIZE(expected)));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(samples); ++i)
    {
        ASSERT_NEAR(expected[i] * 32767.0f, samples[i], 0.5f);
    }

    stb_vorbis_close(reference);
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, UINT32_MAX, &bytes));
    ASSERT_EQ((279300U - 128U) * sizeof(float), bytes);
    ASSERT_EQ(dmSoundCodec::RESULT_END_OF_STREAM, decoder->m_SkipInStream(stream, sizeof(float), &bytes));
    ASSERT_EQ(176400 + 279300, decoder->m_GetInternalStreamPosition(stream));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_ResetStream(stream));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, UINT32_MAX, &bytes));
    ASSERT_EQ((176400U + 279300U) * sizeof(float), bytes);

    // The same codebooks with a different sample rate must still be rejected on rewind.
    input.m_Bytes = second_page;
    input.m_Size = input.m_Available = EXPLOSION_LOW_MONO_OGG_SIZE;
    WriteLE32(identification + 12, 22050);
    WriteLE32(second_page + 22, 0);
    WriteLE32(second_page + 22, OggCrc(second_page, page_size));
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_ResetStream(stream));
    ASSERT_EQ(dmSoundCodec::RESULT_UNSUPPORTED, decoder->m_DecodeStream(stream, out, sizeof(samples), &bytes));
    ASSERT_EQ(0U, bytes);
    decoder->m_CloseStream(stream);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}
#else
struct StarvedVorbisTestData
{
    StreamingVorbisTestData m_Stream;
    uint32_t                m_StarvedReads;
};

static dmSound::Result ReadVorbisAfterStall(void* context, uint32_t offset, uint32_t size, void* out, uint32_t* read)
{
    StarvedVorbisTestData* data = (StarvedVorbisTestData*)context;
    if (offset == data->m_Stream.m_Available && ++data->m_StarvedReads == 2)
    {
        data->m_Stream.m_Available = data->m_Stream.m_Size;
    }

    return ReadStreamingVorbis(&data->m_Stream, offset, size, out, read);
}

// OpenAL must yield on an empty read and resume the same stream on the next update.
TEST(SoundDecoder, VorbisOpenALResumesAfterStarvation)
{
    StarvedVorbisTestData input = { { LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, 0 }, 0 };
    uint32_t page_size;
    ASSERT_TRUE(GetOggPage(input.m_Stream.m_Bytes, input.m_Stream.m_Size, 2, &input.m_Stream.m_Available, &page_size));

    dmSound::InitializeParams params;
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::HSoundData data;
    dmSound::HSoundInstance instance;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadVorbisAfterStall, &input, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    EXPECT_EQ(1U, input.m_StarvedReads);
    EXPECT_TRUE(dmSound::IsPlaying(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    EXPECT_EQ(2U, input.m_StarvedReads);
    EXPECT_TRUE(dmSound::IsPlaying(instance));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// OpenAL devices without float32 support can play stereo Vorbis as interleaved PCM16.
TEST(SoundDecoder, VorbisInterleavedPCM16)
{
    dmSound::InitializeParams params;
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmSound::HSoundData data;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &data, 0));
    const dmSoundCodec::DecoderInfo* decoder = dmSoundCodec::FindBestDecoder(dmSoundCodec::FORMAT_VORBIS);
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, decoder);
    dmSoundCodec::HDecodeStream stream;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(data, &stream));
    dmSoundCodec::Info info;
    decoder->m_GetStreamInfo(stream, &info);
    ASSERT_TRUE(info.m_IsInterleaved);
    ASSERT_EQ(16U, info.m_BitsPerSample);
    ASSERT_EQ(2U, info.m_Channels);

    int error;
    stb_vorbis* reference = stb_vorbis_open_memory(LAYER_GUITAR_A_OGG, LAYER_GUITAR_A_OGG_SIZE, &error, 0);
    ASSERT_NE((stb_vorbis*)0, reference);
    int16_t DM_ALIGNED(16) samples[515];
    int16_t expected[514];
    const uint32_t skip_frames[] = { 0, 37, 0 };
    for (uint32_t pass = 0; pass < DM_ARRAY_SIZE(skip_frames); ++pass)
    {
        // Exercise aligned stereo, an unaligned source after skipping, and an unaligned destination.
        int16_t* dst = pass == 2 ? samples + 1 : samples;
        char* out[] = { (char*)dst };
        uint32_t bytes;
        ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_ResetStream(stream));
        ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_SkipInStream(stream, skip_frames[pass] * 4, &bytes));
        ASSERT_EQ(skip_frames[pass] * 4, bytes);
        ASSERT_TRUE(stb_vorbis_seek(reference, skip_frames[pass]));
        ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, out, sizeof(expected), &bytes));
        ASSERT_EQ(sizeof(expected), bytes);
        ASSERT_EQ(257, stb_vorbis_get_samples_short_interleaved(reference, 2, expected, DM_ARRAY_SIZE(expected)));
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(expected); ++i)
        {
            ASSERT_NEAR(expected[i], dst[i], 2);
        }
    }

    stb_vorbis_close(reference);
    decoder->m_CloseStream(stream);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}
#endif

// Regression for Ogg/Vorbis files whose metadata pushes the setup headers past
// the first input block.
TEST(SoundDecoder, VorbisLargeStartupComment)
{
    dmArray<uint8_t> ogg;
    ASSERT_TRUE(MakeOggWithLargeVorbisComment(MONO_RESAMPLE_FRAMECOUNT_16000_OGG, MONO_RESAMPLE_FRAMECOUNT_16000_OGG_SIZE, 2, ogg));

    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 2048;
    params.m_UseThread = false;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

    dmSound::HSoundData sound_data = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(ogg.Begin(), ogg.Size(), dmSound::SOUND_DATA_TYPE_OGG_VORBIS, &sound_data, dmHashString64("large_startup_comment_ogg")));

    const dmSoundCodec::DecoderInfo* decoder = dmSoundCodec::FindBestDecoder(dmSoundCodec::FORMAT_VORBIS);
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, decoder);

    dmSoundCodec::HDecodeStream stream = 0;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_OpenStream(sound_data, &stream));

    dmSoundCodec::Info info;
    decoder->m_GetStreamInfo(stream, &info);
    ASSERT_EQ((uint8_t)1, info.m_Channels);
    ASSERT_EQ((uint32_t)16000, info.m_Rate);

    float samples[64];
    char* buffers[1] = {(char*)samples};
    uint32_t decoded = 0;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, decoder->m_DecodeStream(stream, buffers, sizeof(samples), &decoded));
    ASSERT_GT(decoded, 0U);

    decoder->m_CloseStream(stream);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(sound_data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// Models a cache containing only the first m_Available bytes of a complete file.
// The test releases the rest explicitly, so no threads, I/O, or sleeps are needed.
struct StreamingSoundData
{
    const uint8_t*  m_Data;
    uint32_t        m_Size;
    uint32_t        m_Available;
    uint32_t        m_EmptyReads;
    dmSound::Result m_UnavailableResult;
};

// Reads stop at the cache boundary. Reaching that boundary means temporary
// starvation; only reaching the full file size means a real end of stream.
static dmSound::Result ReadStreamingSoundData(void* context, uint32_t offset, uint32_t size, void* out, uint32_t* out_size)
{
    StreamingSoundData* data = (StreamingSoundData*)context;
    *out_size = 0;
    if (offset >= data->m_Size)
    {
        return dmSound::RESULT_END_OF_STREAM;
    }

    if (offset >= data->m_Available)
    {
        // Bound a broken decoder's retry loop so the regression fails instead
        // of hanging the test process. Tests also assert this limit is not hit.
        if (++data->m_EmptyReads > 64)
        {
            return dmSound::RESULT_END_OF_STREAM;
        }

        return data->m_UnavailableResult;
    }

    *out_size = dmMath::Min(size, data->m_Available - offset);
    memcpy(out, data->m_Data + offset, *out_size);
    return *out_size == size ? dmSound::RESULT_OK : dmSound::RESULT_PARTIAL_DATA;
}

// Shares the same encoded file between a fully loaded reference (index 0) and
// a streaming source (index 1). Loopback captures mixer output without an audio device.
struct SoundStreamingTest : jc_test_base_class
{
    StreamingSoundData               m_Source;
    dmArray<uint8_t>                 m_Opus;
    dmSound::HSoundData              m_Data[2];
    dmSound::HSoundInstance          m_Instance;
    const dmSoundCodec::DecoderInfo* m_Decoder;
    dmSoundCodec::HDecodeStream      m_Stream[2];

    void SetUp() override
    {
        memset(&m_Source, 0, sizeof(m_Source));
        memset(m_Data, 0, sizeof(m_Data));
        memset(m_Stream, 0, sizeof(m_Stream));
        m_Instance = 0;
        m_Decoder = 0;
        m_Source.m_UnavailableResult = dmSound::RESULT_PARTIAL_DATA;

        dmSound::InitializeParams params;
        params.m_OutputDevice = "loopback";
        params.m_FrameCount = 256;
        params.m_UseThread = false;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    }

    void TearDown() override
    {
        if (m_Instance)
        {
            dmSound::DeleteSoundInstance(m_Instance);
        }

        for (uint32_t i = 0; i < 2; ++i)
        {
            if (m_Stream[i])
            {
                m_Decoder->m_CloseStream(m_Stream[i]);
            }

            if (m_Data[i])
            {
                dmSound::DeleteSoundData(m_Data[i]);
            }
        }

        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
    }

    // 'available' must include the headers needed to open the decoder, but stop
    // inside metadata or audio that the decoder will need during playback.
    void CreateSoundData(const uint8_t* data, uint32_t size, uint32_t available, dmSound::SoundDataType type)
    {
        m_Source.m_Data = data;
        m_Source.m_Size = size;
        m_Source.m_Available = available;
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(data, size, type, &m_Data[0], 0));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundDataStreaming(ReadStreamingSoundData, &m_Source, type, &m_Data[1], 0));
    }

    // Drain the cached input, verify the decoder yields without advancing, then
    // release the rest and compare every decoded byte through end of stream.
    void VerifyDecode(const char* decoder_name)
    {
        m_Decoder = dmSoundCodec::FindDecoderByName(decoder_name);
        ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, m_Decoder);
        for (uint32_t i = 0; i < 2; ++i)
        {
            ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_OpenStream(m_Data[i], &m_Stream[i]));
            dmSoundCodec::Info info;
            m_Decoder->m_GetStreamInfo(m_Stream[i], &info);
            ASSERT_EQ(1U, (uint32_t)info.m_Channels);
        }

        m_Source.m_EmptyReads = 0;

        // Both 16-bit PCM and float decoders fit in these aligned mono buffers.
        float streamed[256];
        float reference[256];
        char* streamed_buffers[] = { (char*)streamed };
        char* reference_buffers[] = { (char*)reference };
        uint32_t total_decoded = 0;
        bool resumed = false;
        bool ended = false;
        for (uint32_t update = 0; update < 4096 && !ended; ++update)
        {
            uint32_t decoded = 0;
            dmSoundCodec::Result result = m_Decoder->m_DecodeStream(m_Stream[1], streamed_buffers, sizeof(streamed), &decoded);
            ASSERT_LE(m_Source.m_EmptyReads, 64U);
            if (result == dmSoundCodec::RESULT_END_OF_STREAM)
            {
                // Matching samples so far is not enough: both streams must end
                // together to catch truncated output as well as sample corruption.
                ASSERT_TRUE(resumed);
                ASSERT_EQ(0U, decoded);
                uint32_t reference_decoded = 0;
                ASSERT_EQ(dmSoundCodec::RESULT_END_OF_STREAM, m_Decoder->m_DecodeStream(m_Stream[0], reference_buffers, sizeof(reference), &reference_decoded));
                ASSERT_EQ(0U, reference_decoded);
                ended = true;
                continue;
            }

            ASSERT_EQ(dmSoundCodec::RESULT_OK, result);
            if (decoded == 0)
            {
                ASSERT_FALSE(resumed);
                ASSERT_GT(m_Source.m_EmptyReads, 0U);
                // Repeated starvation must preserve the decoder state too.
                int64_t position = m_Decoder->m_GetInternalStreamPosition(m_Stream[1]);
                ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[1], streamed_buffers, sizeof(streamed), &decoded));
                ASSERT_EQ(0U, decoded);
                ASSERT_EQ(position, m_Decoder->m_GetInternalStreamPosition(m_Stream[1]));
                ASSERT_LE(m_Source.m_EmptyReads, 64U);
                // Simulate the pending chunk arriving before the next decode call.
                m_Source.m_Available = m_Source.m_Size;
                resumed = true;
                continue;
            }

            // A streaming read can produce a short block. Advance the reference
            // by exactly that amount to compare the same part of the audio.
            uint32_t reference_decoded = 0;
            ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[0], reference_buffers, decoded, &reference_decoded));
            ASSERT_EQ(decoded, reference_decoded);
            ASSERT_EQ(0, memcmp(reference, streamed, decoded));
            total_decoded += decoded;
        }

        ASSERT_TRUE(ended);
        ASSERT_GT(total_decoded, 0U);
    }

    void VerifyPlaybackRetry();
};

static const uint8_t MONO_PCM16_WAV[] = {
    'R', 'I', 'F', 'F', 40, 0, 0, 0, 'W', 'A', 'V', 'E',
    'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
    0x22, 0x56, 0, 0, 0x44, 0xac, 0, 0, 2, 0, 16, 0,
    'd', 'a', 't', 'a', 4, 0, 0, 0, 0x34, 0x12, 0xcc, 0xed
};

// PCM16 must resume at a split sample and return both signed samples in host byte order.
TEST_F(SoundStreamingTest, WavPCM16ByteOrder)
{
    CreateSoundData(MONO_PCM16_WAV, sizeof(MONO_PCM16_WAV), sizeof(MONO_PCM16_WAV) - 1, dmSound::SOUND_DATA_TYPE_WAV);
    m_Decoder = dmSoundCodec::FindDecoderByName("WavDecoder");
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, m_Decoder);
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_OpenStream(m_Data[1], &m_Stream[1]));
    dmSoundCodec::Info info;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_GetStreamInfo(m_Stream[1], &info));
    ASSERT_EQ(22050U, info.m_Rate);
    ASSERT_EQ(4U, info.m_Size);

    int16_t samples[2];
    char* out[] = { (char*)samples };
    uint32_t decoded;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[1], out, sizeof(samples), &decoded));
    ASSERT_EQ(sizeof(int16_t), decoded);
    ASSERT_EQ(0x1234, samples[0]);

    m_Source.m_Available = m_Source.m_Size;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[1], out, sizeof(samples), &decoded));
    ASSERT_EQ(sizeof(int16_t), decoded);
    ASSERT_EQ(-0x1234, samples[0]);
}

// A split sample must survive repeated empty reads until its final byte arrives.
TEST_F(SoundStreamingTest, WavPCM16DelayedFinalByte)
{
    CreateSoundData(MONO_PCM16_WAV, sizeof(MONO_PCM16_WAV), sizeof(MONO_PCM16_WAV) - 1, dmSound::SOUND_DATA_TYPE_WAV);
    VerifyDecode("WavDecoder");
}

// A missing final byte must end both resident and streamed playback without retrying forever.
TEST_F(SoundStreamingTest, WavPCM16MissingFinalByte)
{
    const uint32_t size = sizeof(MONO_PCM16_WAV) - 1;
    CreateSoundData(MONO_PCM16_WAV, size, size, dmSound::SOUND_DATA_TYPE_WAV);
    for (uint32_t i = 0; i < 2; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(m_Data[i], &m_Instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(m_Instance));
        for (uint32_t update = 0; update < 64 && dmSound::IsPlaying(m_Instance); ++update)
        {
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
        }
        EXPECT_FALSE(dmSound::IsPlaying(m_Instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(m_Instance));
        m_Instance = 0;
    }
}

// Splitting the first stereo PCM16 frame at any byte must preserve channel order on resume.
TEST_F(SoundStreamingTest, WavPCM16StereoPlaybackRetry)
{
    const uint8_t wav[] = {
        'R', 'I', 'F', 'F', 52, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
        0x44, 0xac, 0, 0, 0x10, 0xb1, 2, 0, 4, 0, 16, 0,
        'd', 'a', 't', 'a', 16, 0, 0, 0,
        0x12, 0x40, 0x34, 0xc0, 0x56, 0x30, 0x78, 0xd0,
        0x9a, 0x20, 0xbc, 0xe0, 0xde, 0x10, 0xf0, 0xf0
    };
    const uint32_t header_size = 44;
    CreateSoundData(wav, sizeof(wav), header_size, dmSound::SOUND_DATA_TYPE_WAV);
    for (uint32_t split = 1; split < 4; ++split)
    {
        m_Source.m_Available = header_size + split;
        VerifyPlaybackRetry();
        ASSERT_GE(g_LoopbackDevice->m_AllOutput.Size(), 2U);
        EXPECT_GT(g_LoopbackDevice->m_AllOutput[0], 0);
        EXPECT_LT(g_LoopbackDevice->m_AllOutput[1], 0);
    }
}

// An IMA block with zero deltas must preserve its signed little-endian predictor.
TEST_F(SoundStreamingTest, WavIMAPredictorByteOrder)
{
    const uint8_t wav[] = {
        'R', 'I', 'F', 'F', 48, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 20, 0, 0, 0, 0x11, 0, 1, 0,
        0x22, 0x56, 0, 0, 0x90, 0x4c, 0, 0, 8, 0, 4, 0, 2, 0, 9, 0,
        'd', 'a', 't', 'a', 8, 0, 0, 0, 0xcc, 0xed, 0, 0, 0, 0, 0, 0
    };
    CreateSoundData(wav, sizeof(wav), sizeof(wav), dmSound::SOUND_DATA_TYPE_WAV);
    m_Decoder = dmSoundCodec::FindDecoderByName("WavDecoder");
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, m_Decoder);
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_OpenStream(m_Data[0], &m_Stream[0]));
    int16_t samples[8];
    char* out[] = { (char*)samples };
    uint32_t decoded;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[0], out, sizeof(samples), &decoded));
    ASSERT_EQ(sizeof(samples), decoded);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(samples); ++i)
    {
        ASSERT_EQ(-0x1234, samples[i]);
    }
}

// Each stereo IMA channel stores eight deltas in a little-endian word. Reversing its bytes changes the sample order.
TEST_F(SoundStreamingTest, WavIMAStereoByteOrder)
{
    const uint8_t wav[] = {
        'R', 'I', 'F', 'F', 56, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 20, 0, 0, 0, 0x11, 0, 2, 0,
        0x22, 0x56, 0, 0, 0x20, 0x99, 0, 0, 16, 0, 4, 0, 2, 0, 9, 0,
        'd', 'a', 't', 'a', 16, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0,
        0x11, 0x22, 0x33, 0x00, 0x99, 0xaa, 0xbb, 0x88
    };
    CreateSoundData(wav, sizeof(wav), sizeof(wav), dmSound::SOUND_DATA_TYPE_WAV);
    m_Decoder = dmSoundCodec::FindDecoderByName("WavDecoder");
    ASSERT_NE((const dmSoundCodec::DecoderInfo*)0, m_Decoder);
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_OpenStream(m_Data[0], &m_Stream[0]));

    const int16_t expected[] = { 1, -1, 2, -2, 5, -5, 8, -8, 12, -12, 16, -16, 16, -16, 16, -16 };
    int16_t samples[DM_ARRAY_SIZE(expected)];
    char* out[] = { (char*)samples };
    uint32_t decoded;
    ASSERT_EQ(dmSoundCodec::RESULT_OK, m_Decoder->m_DecodeStream(m_Stream[0], out, sizeof(samples), &decoded));
    ASSERT_EQ(sizeof(samples), decoded);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(samples); ++i)
    {
        ASSERT_EQ(expected[i], samples[i]);
    }
}

// Verifies PCM streaming resumes without losing or repeating samples after an empty read.
TEST_F(SoundStreamingTest, WavDecodeRetry)
{
    // The WAV header is available; the cache ends partway through the PCM data.
    CreateSoundData(MONO_TONE_440_44100_11025_WAV, MONO_TONE_440_44100_11025_WAV_SIZE, 4096, dmSound::SOUND_DATA_TYPE_WAV);
    VerifyDecode("WavDecoder");
}

// Verifies the same sample comparison for Vorbis using its explicit input-dry result.
TEST_F(SoundStreamingTest, OggDecodeRetry)
{
    // This fixture's setup headers fit in 4096 bytes, but its audio does not.
    // Signal that input is temporarily unavailable with RESULT_NO_DATA.
    m_Source.m_UnavailableResult = dmSound::RESULT_NO_DATA;
    CreateSoundData(MONO_RESAMPLE_FRAMECOUNT_16000_OGG, MONO_RESAMPLE_FRAMECOUNT_16000_OGG_SIZE, 4096, dmSound::SOUND_DATA_TYPE_OGG_VORBIS);
    VerifyDecode("VorbisDecoder");
}

// Guards against spinning or losing the remaining skip state when OpusTags is only partly cached.
TEST_F(SoundStreamingTest, OpusTagsDecodeRetry)
{
    ASSERT_TRUE(MakeOpusWithLargeTags(MONO_RESAMPLE_FRAMECOUNT_16000_OPUS, MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE, m_Opus));
    // The initial cache ends inside the enlarged tags page, before any audio.
    CreateSoundData(m_Opus.Begin(), m_Opus.Size(), 16 * 1024, dmSound::SOUND_DATA_TYPE_OPUS);
    VerifyDecode("OpusDecoder");
}

// Verifies an incomplete Opus audio packet survives starvation without skipped or repeated samples.
TEST_F(SoundStreamingTest, OpusPacketDecodeRetry)
{
    uint32_t page_offset;
    uint32_t page_size;
    ASSERT_TRUE(GetOggPage(MONO_RESAMPLE_FRAMECOUNT_16000_OPUS, MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE, 2, &page_offset, &page_size));
    // Page 2 is the first audio page. Include its header and lacing table,
    // then only 13 bytes of its first packet so decoding must wait for the rest.
    uint32_t available = page_offset + 27 + MONO_RESAMPLE_FRAMECOUNT_16000_OPUS[page_offset + 26] + 13;
    CreateSoundData(MONO_RESAMPLE_FRAMECOUNT_16000_OPUS, MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE, available, dmSound::SOUND_DATA_TYPE_OPUS);
    VerifyDecode("OpusDecoder");
}

// Verifies Update yields during OpusTags starvation and resumes with the same mixer output as a loaded file.
TEST_F(SoundStreamingTest, OpusTagsPlaybackRetry)
{
    ASSERT_TRUE(MakeOpusWithLargeTags(MONO_RESAMPLE_FRAMECOUNT_16000_OPUS, MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE, m_Opus));
    CreateSoundData(m_Opus.Begin(), m_Opus.Size(), 16 * 1024, dmSound::SOUND_DATA_TYPE_OPUS);
    VerifyPlaybackRetry();
}

void SoundStreamingTest::VerifyPlaybackRetry()
{
    // Record a complete reference playback first, then replay through the streaming
    // callback. Compare the final mixed samples, including resampling and the tail.
    dmArray<int16_t> reference;
    for (uint32_t i = 0; i < 2; ++i)
    {
        g_LoopbackDevice->m_AllOutput.SetSize(0);
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(m_Data[i], &m_Instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(m_Instance));
        if (i == 1)
        {
            // Opening the decoder can prefetch beyond the available data too.
            // Count only reads made by Update when checking playback starvation.
            m_Source.m_EmptyReads = 0;
            // Loopback may need several updates before it requests another buffer.
            // Wait for the callback's empty-read signal, with a bound to catch failure.
            for (uint32_t update = 0; update < 64 && m_Source.m_EmptyReads == 0; ++update)
            {
                ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
            }

            ASSERT_GT(m_Source.m_EmptyReads, 0U);
            ASSERT_LE(m_Source.m_EmptyReads, 64U);
            // The mixer may queue silence while waiting for the first frame.
            // Playback must stay active at sample zero.
            ASSERT_TRUE(dmSound::IsPlaying(m_Instance));
            ASSERT_EQ(0, dmSound::GetInternalPos(m_Instance));
            for (uint32_t sample = 0; sample < g_LoopbackDevice->m_AllOutput.Size(); ++sample)
            {
                ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[sample]);
            }

            // Only the silence queued while waiting is excluded from the comparison.
            g_LoopbackDevice->m_AllOutput.SetSize(0);
            m_Source.m_Available = m_Source.m_Size;
        }

        for (uint32_t update = 0; update < 4096 && dmSound::IsPlaying(m_Instance); ++update)
        {
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
        }

        ASSERT_FALSE(dmSound::IsPlaying(m_Instance));
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(m_Instance));
        m_Instance = 0;
        if (i == 0)
        {
            ASSERT_GT(g_LoopbackDevice->m_AllOutput.Size(), 0U);
            reference.SetCapacity(g_LoopbackDevice->m_AllOutput.Size());
            reference.PushArray(g_LoopbackDevice->m_AllOutput.Begin(), g_LoopbackDevice->m_AllOutput.Size());
        }
        else
        {
            ASSERT_EQ(reference.Size(), g_LoopbackDevice->m_AllOutput.Size());
            ASSERT_EQ(0, memcmp(reference.Begin(), g_LoopbackDevice->m_AllOutput.Begin(), reference.Size() * sizeof(int16_t)));
        }
    }
}

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundVerifyOpusTest, Mix)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("verifying opus mix: frames: %d\n", params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

TEST_P(dmSoundVerifyOpusTest, Kill)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    int tick = 0;
    int killTick = 16;
    int killed = 0;
    printf("verifying opus kill: frames: %d killing on: %d\n", params.m_FrameCount, killTick);

    dmSound::HSoundInstance instanceA = 0;
    dmSound::HSoundInstance instanceB = 0;
    r = dmSound::NewSoundInstance(sd, &instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceA);

    r = dmSound::NewSoundInstance(sd, &instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceB);

    r = dmSound::Play(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::Play(instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);


    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        if (0 == killed && ++tick == killTick) {
            r =  dmSound::Stop(instanceB);
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::DeleteSoundInstance(instanceB);
            killed = 1;
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
        }
    } while (dmSound::IsPlaying(instanceA));

    if (0 == killed) {
        r = dmSound::DeleteSoundInstance(instanceB);
    }
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundInstance(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the Skip function skips the correct number of samples
TEST_P(dmSoundVerifyOpusTest, SkipSync)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.5f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);

        int64_t pos_1 = dmSound::GetInternalPos(instance);
        int64_t pos_2 = dmSound::GetInternalPos(muted_instance);
        ASSERT_EQ(pos_1, pos_2); // If these numbers differ, then the Skip function isn't working correctly
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the ref counted for HSoundData works correct
TEST_P(dmSoundVerifyOpusTest, SoundDataRefCount)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.5f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    ASSERT_EQ(dmSound::GetRefCount(sd), 3);
    dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::GetRefCount(sd), 2);

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 0);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_verify_opus_test[] = {TestParams("loopback",
                                            MONO_RESAMPLE_FRAMECOUNT_16000_OPUS,
                                            MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE,
                                            dmSound::SOUND_DATA_TYPE_OPUS,
                                            2000,
                                            44100,
                                            35200,
                                            2048,
                                            1)};
INSTANTIATE_TEST_CASE_P(dmSoundVerifyOpusTest, dmSoundVerifyOpusTest, jc_test_values_in(params_verify_opus_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundVerifyAdpcmTest, Mix)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    printf("verifying adpcm mix: frames: %d\n", params.m_FrameCount);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

TEST_P(dmSoundVerifyAdpcmTest, Kill)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    int tick = 0;
    int killTick = 16;
    int killed = 0;
    printf("verifying adpcm kill: frames: %d killing on: %d\n", params.m_FrameCount, killTick);

    dmSound::HSoundInstance instanceA = 0;
    dmSound::HSoundInstance instanceB = 0;
    r = dmSound::NewSoundInstance(sd, &instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceA);

    r = dmSound::NewSoundInstance(sd, &instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instanceB);

    r = dmSound::Play(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::Play(instanceB);
    ASSERT_EQ(dmSound::RESULT_OK, r);


    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        if (0 == killed && ++tick == killTick) {
            r =  dmSound::Stop(instanceB);
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::DeleteSoundInstance(instanceB);
            killed = 1;
            ASSERT_EQ(dmSound::RESULT_OK, r);
            r = dmSound::Update();
            ASSERT_EQ(dmSound::RESULT_OK, r);
        }
    } while (dmSound::IsPlaying(instanceA));

    if (0 == killed) {
        r = dmSound::DeleteSoundInstance(instanceB);
    }
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundInstance(instanceA);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the Skip function skips the correct number of samples
TEST_P(dmSoundVerifyAdpcmTest, SkipSync)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);

        int64_t pos_1 = dmSound::GetInternalPos(instance);
        int64_t pos_2 = dmSound::GetInternalPos(muted_instance);
        ASSERT_EQ(pos_1, pos_2); // If these numbers differ, then the Skip function isn't working correctly
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

// Verifies that the ref counted for HSoundData works correct
TEST_P(dmSoundVerifyAdpcmTest, SoundDataRefCount)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.5f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    // We create a muted instance, to make sure that they end at the same time
    dmSound::HSoundInstance muted_instance = 0;
    r = dmSound::NewSoundInstance(sd, &muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, muted_instance);

    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0,0,0,0)); // gain 0
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(muted_instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(muted_instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    ASSERT_EQ(dmSound::GetRefCount(sd), 3);
    dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::GetRefCount(sd), 2);

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundInstance(muted_instance);
    ASSERT_EQ(dmSound::GetRefCount(sd), 0);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_verify_adpcm_test[] = {TestParams("loopback",
                                            MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV,
                                            MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV_SIZE,
                                            dmSound::SOUND_DATA_TYPE_WAV,
                                            2000,
                                            44100,
                                            35200,
                                            2048,
                                            1)};
INSTANTIATE_TEST_CASE_P(dmSoundVerifyAdpcmTest, dmSoundVerifyAdpcmTest, jc_test_values_in(params_verify_adpcm_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundTestPlayTest, Panning)
{

    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    float a = 0.0f;

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_PAN, dmVMath::Vector4(cosf(a),0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    bool playing = false;
    float duration = SoundTestPlaybackDuration(params, 0.5f);
    uint64_t tstart = dmTime::GetMonotonicTime();
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        a += M_PI / 20000000.0f;
        if (a > M_PI*2) {
            a-= M_PI*2;
        }
        float pan = cosf(a);
        r = dmSound::SetParameter(instance, dmSound::PARAMETER_PAN, dmVMath::Vector4(pan,0,0,0));
        ASSERT_EQ(dmSound::RESULT_OK, r);

        uint64_t tend = dmTime::GetMonotonicTime();
        float elapsed = (tend - tstart) / 1000000.0f;

        playing = elapsed <= duration && dmSound::IsPlaying(instance);

    } while (playing);

    if (dmSound::IsPlaying(instance))
    {
        r = dmSound::Stop(instance);
        ASSERT_EQ(dmSound::RESULT_OK, r);
    }

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

TEST_P(dmSoundTestPlaySpeedTest, PlaySpeed)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    r = dmSound::SetLooping(instance, 1, params.m_Loopcount);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(params.m_Speed,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    float a = 0.0f;
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
        a += M_PI / 20000000.0f;
        if (a > M_PI*2) {
            a-= M_PI*2;
        }
        r = dmSound::SetParameter(instance, dmSound::PARAMETER_PAN, dmVMath::Vector4(cosf(a),0,0,0));
        ASSERT_EQ(dmSound::RESULT_OK, r);

    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

#define SOUND_TEST(DEVICE, CHANNELS, TONE, SAMPLE_RATE, NUM_FRAMES, BUFFERSIZE, NUM_CHANNELS) \
    TestParams(DEVICE, \
                CHANNELS ## _TONE_ ## TONE ## _ ## SAMPLE_RATE ## _ ## NUM_FRAMES ## _WAV, \
                CHANNELS ## _TONE_ ## TONE ## _ ## SAMPLE_RATE ## _ ## NUM_FRAMES ## _WAV_SIZE, \
                dmSound::SOUND_DATA_TYPE_WAV, \
                TONE, \
                SAMPLE_RATE, \
                NUM_FRAMES, \
                BUFFERSIZE, \
                NUM_CHANNELS)

const TestParams params_test_play_test[] = {

    SOUND_TEST("default", MONO, 2000, 22050, 5512, 2048, 1),
    SOUND_TEST("default", MONO, 2000, 32000, 8000, 2048, 1),
    SOUND_TEST("default", MONO, 2000, 44000, 11000, 2048, 1),
    SOUND_TEST("default", MONO, 2000, 44100, 11025, 2048, 1),
    SOUND_TEST("default", MONO, 2000, 48000, 12000, 2048, 1),
    SOUND_TEST("default", MONO, 440, 22050, 5512, 2048, 1),
    SOUND_TEST("default", MONO, 440, 32000, 8000, 2048, 1),
    SOUND_TEST("default", MONO, 440, 44000, 11000, 2048, 1),
    SOUND_TEST("default", MONO, 440, 44100, 11025, 2048, 1),
    SOUND_TEST("default", MONO, 440, 48000, 12000, 2048, 1),

    SOUND_TEST("default", STEREO, 440, 22050, 5512, 2048, 2),
    SOUND_TEST("default", STEREO, 440, 32000, 8000, 2048, 2),
    SOUND_TEST("default", STEREO, 440, 44000, 11000, 2048, 2),
    SOUND_TEST("default", STEREO, 440, 44100, 11025, 2048, 2),
    SOUND_TEST("default", STEREO, 440, 48000, 12000, 2048, 2),
    SOUND_TEST("default", STEREO, 2000, 22050, 5512, 2048, 2),
    SOUND_TEST("default", STEREO, 2000, 32000, 8000, 2048, 2),
    SOUND_TEST("default", STEREO, 2000, 44000, 11000, 2048, 2),
    SOUND_TEST("default", STEREO, 2000, 44100, 11025, 2048, 2),
    SOUND_TEST("default", STEREO, 2000, 48000, 12000, 2048, 2),

    TestParams("default", AMBIENCE_OPUS, AMBIENCE_OPUS_SIZE, dmSound::SOUND_DATA_TYPE_OPUS, 0, 0, 0, 2048, 2),
//  TestParams("default", MUSIC_OPUS, MUSIC_OPUS_SIZE, dmSound::SOUND_DATA_TYPE_OPUS, 0, 0, 0, 2048, 2),
    TestParams("default", MONO_RESAMPLE_FRAMECOUNT_16000_OPUS, MONO_RESAMPLE_FRAMECOUNT_16000_OPUS_SIZE, dmSound::SOUND_DATA_TYPE_OPUS, 0, 0, 0, 2048, 1),

    TestParams("default", AMBIENCE_ADPCM_WAV, AMBIENCE_ADPCM_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, 0, 0, 0, 2048, 2),
//  TestParams("default", MUSIC_ADPCM_WAV, MUSIC_ADPCM_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, 0, 0, 0, 2048, 2),
    TestParams("default", MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV, MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, 0, 0, 0, 2048, 1),
};
INSTANTIATE_TEST_CASE_P(dmSoundTestPlayTest, dmSoundTestPlayTest, jc_test_values_in(params_test_play_test));

const TestParams params_test_play_speed_test[] = {
    TestParams("default",
            MONO_TONE_440_44100_11025_WAV,
            MONO_TONE_440_44100_11025_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            2.0f,
            0       // loopcount. Increase it to stress the mix algorithm when testing by listening.
    ),
    TestParams("default",
            MONO_TONE_440_32000_8000_WAV,
            MONO_TONE_440_32000_8000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            2.0f,
            0
    ),
    TestParams("default",
            STEREO_TONE_440_32000_8000_WAV,
            STEREO_TONE_440_32000_8000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            2.0f,
            0
    ),
    TestParams("default",
            MONO_TONE_440_44100_11025_WAV,
            MONO_TONE_440_44100_11025_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            0.5f,
            0
    ),
    TestParams("default",
            STEREO_TONE_440_32000_8000_WAV,
            STEREO_TONE_440_32000_8000_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            32000,
            64000,
            2048,
            0.0f,
            0.5f,
            0
    ),
    TestParams("default",
            MONO_TONE_440_44100_11025_WAV,
            MONO_TONE_440_44100_11025_WAV_SIZE,
            dmSound::SOUND_DATA_TYPE_WAV,
            440,
            44100,
            88200,
            2048,
            0.0f,
            2.159f,     // float speed - this would result in crackling sounds in #5613
            5           // loop 5 times
    ),
};
INSTANTIATE_TEST_CASE_P(dmSoundTestPlaySpeedTest, dmSoundTestPlaySpeedTest, jc_test_values_in(params_test_play_speed_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundVerifyWavTest, Mix)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;

    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    uint64_t tstart = dmTime::GetMonotonicTime();

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    uint64_t tend = dmTime::GetMonotonicTime();
    ASSERT_GT(250u, tend-tstart);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);
    } while (dmSound::IsPlaying(instance));

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_verify_wav_test[] = {TestParams("loopback",
                                            DEF2938_WAV,
                                            DEF2938_WAV_SIZE,
                                            dmSound::SOUND_DATA_TYPE_WAV,
                                            2000,
                                            22050,
                                            35200,
                                            2048,
                                            0)};
INSTANTIATE_TEST_CASE_P(dmSoundVerifyWavTest, dmSoundVerifyWavTest, jc_test_values_in(params_verify_wav_test));
#endif

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
TEST_P(dmSoundMixerTest, Mixer)
{
    TestParams2 params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd1 = 0;
    dmSound::HSoundData sd2 = 0;
    dmSound::NewSoundData(params.m_Sound1, params.m_SoundSize1, params.m_Type1, &sd1, 1234);
    dmSound::NewSoundData(params.m_Sound2, params.m_SoundSize2, params.m_Type2, &sd2, 1234);

    printf("tone1: %d, rate1: %d, frames1: %d, tone2: %d, rate2: %d, frames2: %d\n",
            params.m_ToneRate1, params.m_MixRate1, params.m_FrameCount1,
            params.m_ToneRate2, params.m_MixRate2, params.m_FrameCount2);


    float master_gain = 0.9f;

    r = dmSound::SetGroupGain(dmHashString64("master"), master_gain);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    master_gain = GainToScale(master_gain);

    r = dmSound::AddGroup("g1");
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::AddGroup("g2");
    ASSERT_EQ(dmSound::RESULT_OK, r);


    dmhash_t groups[dmSound::MAX_GROUPS];
    uint32_t group_count = dmSound::MAX_GROUPS;
    dmSound::GetGroupHashes(&group_count, groups);

    ASSERT_EQ(3, group_count);
    std::set<dmhash_t> testgroups;
    for (uint32_t i = 0; i < group_count; i++) {
        testgroups.insert(groups[i]);
    }

    ASSERT_TRUE(testgroups.find(dmHashString64("master")) != testgroups.end());
    ASSERT_TRUE(testgroups.find(dmHashString64("g1")) != testgroups.end());
    ASSERT_TRUE(testgroups.find(dmHashString64("g2")) != testgroups.end());

    r = dmSound::SetGroupGain(dmHashString64("g1"), params.m_Gain1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::SetGroupGain(dmHashString64("g2"), params.m_Gain2);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    float gain1 = GainToScale(params.m_Gain1);
    float gain2 = GainToScale(params.m_Gain2);

    dmSound::HSoundInstance instance1 = 0;
    dmSound::HSoundInstance instance2 = 0;
    r = dmSound::NewSoundInstance(sd1, &instance1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance1);
    r = dmSound::SetInstanceGroup(instance1, "g1");
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::NewSoundInstance(sd2, &instance2);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance2);
    r = dmSound::SetInstanceGroup(instance2, "g2");
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::Play(instance2);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    do {
        r = dmSound::Update();
        if (!GetParam().m_UseThread)
            ASSERT_EQ(dmSound::RESULT_OK, r);
        dmTime::Sleep(1);
    } while (dmSound::IsPlaying(instance1) || dmSound::IsPlaying(instance2));

    r = dmSound::DeleteSoundInstance(instance1);
    r = dmSound::DeleteSoundInstance(instance2);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    const uint32_t frame_count1 = params.m_FrameCount1;
    const uint32_t frame_count2 = params.m_FrameCount2;
    const float mix_rate1 = params.m_MixRate1;
    const float mix_rate2 = params.m_MixRate2;

    const double f = 44100.0;
    const double level = sin(M_PI_4);                       // center panning introduces this

    const int n1 = (int)(frame_count1 * (f / mix_rate1));
    const int n2 = (int)(frame_count2 * (f / mix_rate2));
    const int n = dmMath::Max(n1, n2);


    float sum_square = 0.0f;
    float last_rms = 0.0f;

    uint64_t delta1 = (uint64_t)(mix_rate1 * (1UL << dmSound::RESAMPLE_FRACTION_BITS) / f);
    uint64_t pos1 = 0;
    uint64_t delta2 = (uint64_t)(mix_rate2 * (1UL << dmSound::RESAMPLE_FRACTION_BITS) / f);
    uint64_t pos2 = 0;
    for (int32_t i = 0; i < n - 1; i++) {

        // Generate comparison data for G1 output
        double ax = GenAndMixTone(pos1, params.m_ToneRate1, params.m_MixRate1, f, frame_count1, params.m_Ramp1, level * gain1);
        // Generate comparison data for G2 output
        double ay = GenAndMixTone(pos2, params.m_ToneRate2, params.m_MixRate2, f, frame_count2, params.m_Ramp2, level * gain2);

        pos1 += delta1;
        pos2 += delta2;

        // Mix groups and apply master gain (& clamp)
        double a = dmMath::Clamp((ax + ay) * master_gain, -32768.0, 32767.0);

        // Note: yes, we do this only for the output from G1
        sum_square += ax * ax;
        if (i % params.m_BufferFrameCount == 0 && i > 0) {
            last_rms = sqrtf(sum_square / (float) params.m_BufferFrameCount);
            sum_square = 0.0f;
            sum_square = 0.0f;
        }

        // Check with actual output...
        // Check with actual output...
        int16_t as = (int16_t) a;

        const int abs_error = 36;
        if ((uint32_t)i > params.m_BufferFrameCount * 2) {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_LoopbackDevice->m_Mutex);

            ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i], as, abs_error);
            ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i + 1], as, abs_error);
            ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i], as, abs_error);
            ASSERT_NEAR(g_LoopbackDevice->m_AllOutput[2 * i + 1], as, abs_error);
        }
    }
    last_rms /= 32767.0f;

    float rms_left, rms_right;
    dmSound::GetGroupRMS(dmHashString64("g1"), params.m_BufferFrameCount / f, &rms_left, &rms_right);
    dmSound::GetGroupRMS(dmHashString64("g1"), params.m_BufferFrameCount / f, &rms_left, &rms_right);
    const float rms_tol = 3.0f;
    ASSERT_NEAR(rms_left, last_rms, rms_tol);
    ASSERT_NEAR(rms_right, last_rms, rms_tol);

    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(g_LoopbackDevice->m_Mutex);

        ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput.Size() % 2);
        for (uint32_t i = 2 * n; i < g_LoopbackDevice->m_AllOutput.Size() / 2; ++i) {
            ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[2 * i]);
            ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[2 * i + 1]);
        }
    }

    r = dmSound::DeleteSoundData(sd1);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    r = dmSound::DeleteSoundData(sd2);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams2 params_mixer_test[] = {
    TestParams2("loopback",
                MONO_TONE_440_22050_44100_WAV,
                MONO_TONE_440_22050_44100_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                22050,
                44100,
                0.8f,
                false,

                MONO_TONE_440_22050_44100_WAV,
                MONO_TONE_440_22050_44100_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                22050,
                44100,
                0.3f,
                false,

                2048,
                false),

    TestParams2("loopback",
                MONO_TONE_440_22050_44100_WAV,
                MONO_TONE_440_22050_44100_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                22050,
                44100,
                0.6f,
                false,

                MONO_TONE_440_32000_64000_WAV,
                MONO_TONE_440_32000_64000_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                32000,
                64000,
                0.4f,
                false,

                2048,
                false),

    TestParams2("loopback",
                MONO_TONERAMP_440_32000_64000_WAV,
                MONO_TONERAMP_440_32000_64000_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                32000,
                64000,
                0.6f,
                true,

                MONO_TONERAMP_440_32000_64000_WAV,
                MONO_TONERAMP_440_32000_64000_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                32000,
                64000,
                0.6f,
                true,

                2048,
                false),

#if !defined(DM_PLATFORM_IOS)
    // Threaded loopback does not make forward progress on iOS device tests.
    TestParams2("loopback",
                MONO_TONE_440_22050_44100_WAV,
                MONO_TONE_440_22050_44100_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                22050,
                44100,
                0.8f,
                false,

                MONO_TONE_440_22050_44100_WAV,
                MONO_TONE_440_22050_44100_WAV_SIZE,
                dmSound::SOUND_DATA_TYPE_WAV,
                440,
                22050,
                44100,
                0.3f,
                false,

                2048,
                true)
#endif
};
INSTANTIATE_TEST_CASE_P(dmSoundMixerTest, dmSoundMixerTest, jc_test_values_in(params_mixer_test));
#endif

DM_DECLARE_SOUND_DEVICE(LoopBackDevice, "loopback", DeviceLoopbackOpen, DeviceLoopbackClose, DeviceLoopbackQueue,
                        DeviceLoopbackFreeBufferSlots, 0, DeviceLoopbackDeviceInfo, DeviceLoopbackRestart, DeviceLoopbackStop);

#if defined(DM_MEMORY_SCOPES) && !defined(DM_TEST_SOUND_USE_OPENAL)
// Only the software mixer owns these buffers. Replacing a clip and growing the buffers
// must leave only the live allocations in each scope.
TEST(SoundSdk, MixerMemory)
{
    dmMemProfile::Initialize();
    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    const HMemoryScope sound = MemoryScopeRegister(0, "Sound");
    const HMemoryScope data = MemoryScopeRegister(sound, "Data");
    const HMemoryScope mixer = MemoryScopeRegister(sound, "Mixer");
    const HMemoryScope pool = MemoryScopeRegister(mixer, "DataPool");
    const HMemoryScope scratch = MemoryScopeRegister(mixer, "DecoderScratch");

    dmSound::InitializeParams params;
    params.m_OutputDevice = "loopback";
    params.m_UseThread = false;
    params.m_MaxInstances = 1;
    params.m_FrameCount = 512;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    dmMemProfile::GetScopeStats(stats);
    EXPECT_GT(stats[pool].m_LiveBytes, 0u);
    const dmMemProfile::ScopeStats initial_mixer = stats[mixer];

    dmSound::HSoundData clip;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_44100_11025_WAV, MONO_TONE_440_44100_11025_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &clip, 0));
    // Resampling 96 kHz to 44.1 kHz requires more history per channel.
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetSoundData(clip, STEREO_TONE_440_96000_24000_WAV, STEREO_TONE_440_96000_24000_WAV_SIZE));
    dmMemProfile::GetScopeStats(stats);
    EXPECT_EQ(2u, stats[data].m_TotalCount);
    EXPECT_EQ(1u, stats[data].m_LiveCount);
    EXPECT_GE(stats[data].m_LiveBytes, STEREO_TONE_440_96000_24000_WAV_SIZE);

    dmSound::HSoundInstance instance;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(clip, &instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
    // Mix two buffers to exercise growth and reuse on the loopback device.
    for (uint32_t i = 0; i < 2 * LOOPBACK_DEVICE_PROCESS_TIME && g_LoopbackDevice->m_TotalBuffersQueued < 2; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    }

    ASSERT_GE(g_LoopbackDevice->m_TotalBuffersQueued, 2u);
    dmMemProfile::GetScopeStats(stats);
    EXPECT_EQ(initial_mixer.m_TotalCount + SOUND_MAX_DECODE_CHANNELS, stats[mixer].m_TotalCount);
    EXPECT_EQ(initial_mixer.m_LiveCount, stats[mixer].m_LiveCount);
    EXPECT_EQ(SOUND_MAX_DECODE_CHANNELS + 1, stats[scratch].m_TotalCount);
    EXPECT_EQ(SOUND_MAX_DECODE_CHANNELS + 1, stats[scratch].m_LiveCount);

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::Stop(instance));
    EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
    EXPECT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(clip));
    EXPECT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
    dmMemProfile::GetScopeStats(stats);
    EXPECT_EQ(0u, stats[data].m_LiveBytes);
    EXPECT_EQ(0u, stats[pool].m_LiveBytes);
    EXPECT_EQ(0u, stats[mixer].m_LiveBytes);
    EXPECT_EQ(0u, stats[scratch].m_LiveBytes);
    dmMemProfile::Finalize();
}
#endif

extern "C" void dmExportedSymbols();

#if !defined(__EMSCRIPTEN__)
static uint8_t* ReadFile(const char* path, uint32_t* file_size)
{
    FILE* f = fopen(path, "rb");
    if (!f)
    {
        dmLogError("Failed to load file %s", path);
        return 0;
    }

    if (fseek(f, 0, SEEK_END) != 0)
    {
        fclose(f);
        dmLogError("Failed to seek to end of file %s", path);
        return 0;
    }

    size_t size = (size_t)ftell(f);
    if (fseek(f, 0, SEEK_SET) != 0)
    {
        fclose(f);
        dmLogError("Failed to seek to start of file %s", path);
        return 0;
    }

    uint8_t* buffer = (uint8_t*)AlignedAlloc(16, size);
    if (!buffer)
    {
        fclose(f);
        return 0;
    }

    size_t nread = fread(buffer, 1, size, f);
    fclose(f);

    if (nread != size)
    {
        AlignedFree(buffer);
        dmLogError("Failed to read %u bytes from file %s", (uint32_t)size, path);
        return 0;
    }

    *file_size = size;
    return buffer;
}

static const char* FindSoundFile(int argc, char** argv, dmSound::SoundDataType* type)
{
    for (int i = 0; i < argc; ++i)
    {
        const char* arg = argv[i];
        const char* suffix = strrchr(arg, '.');
        if (!suffix)
            continue;
        if (dmStrCaseCmp(suffix, ".wav")==0)
        {
            *type = dmSound::SOUND_DATA_TYPE_WAV;
            return arg;
        }

        if (dmStrCaseCmp(suffix, ".ogg")==0)
        {
            *type = dmSound::SOUND_DATA_TYPE_OGG_VORBIS;
            return arg;
        }

        if (dmStrCaseCmp(suffix, ".opus")==0)
        {
            *type = dmSound::SOUND_DATA_TYPE_OPUS;
            return arg;
        }
    }
    return 0;
}

#define CHECK_ERROR(RESULT) \
    if (dmSound::RESULT_OK != RESULT) { \
        fprintf(stderr, "Error: %d on line %d\n", RESULT, __LINE__); \
    }

static int PlaySound(const char* path, dmSound::SoundDataType type)
{
    uint32_t sound_size;
    uint8_t* sound_data = ReadFile(path, &sound_size);
    if (!sound_data)
    {
        fprintf(stderr, "Failed to read file '%s'\n", path);
        return 1;
    }
    printf("Found '%s' of type %d\n", path, type);

    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "default";
    params.m_FrameCount = 2048;//512;//GetParam().m_BufferFrameCount;
    params.m_UseThread = true; // all our desktop platforms support this

    dmSound::Result r = dmSound::Initialize(0, &params);
    CHECK_ERROR(r);

    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(sound_data, sound_size, type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    CHECK_ERROR(r);

    r = dmSound::Play(instance);
    CHECK_ERROR(r);

    printf("Playing sound %s: %d\n", path, (int)dmSound::IsPlaying(instance));

    do {
        r = dmSound::Update();
    } while (dmSound::IsPlaying(instance));

    dmTime::Sleep(1000000);

    r = dmSound::DeleteSoundInstance(instance);
    CHECK_ERROR(r);

    r = dmSound::Finalize();
    CHECK_ERROR(r);

    AlignedFree(sound_data);
    return 0;
}

#endif

#if defined(DM_PLATFORM_MACOS) || defined(DM_PLATFORM_IOS)
TEST(SoundAVAudio, ReconfigureHandlesEngineStoppedAfterRestart)
{
    // The Objective-C++ helper fakes the AVAudio runtime so this exercises the
    // backend reconfigure path without depending on host audio components.
    int result = dmSoundTestAVAudioReconfigureHandlesEngineStoppedAfterRestart();
    if (result == 0)
    {
        SKIP();
    }
    ASSERT_EQ(1, result);
}
#endif

#if !defined(DM_TEST_SOUND_USE_OPENAL)
// A failed open leaves resources usable and voices disabled until Initialize opens the device.
TEST(SoundSdk, DeviceOpenFailureAndRetry)
{
    dmSound::InitializeParams params;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 64;
    params.m_UseThread = false;
    g_LoopbackFailOpen = true;
    dmSound::Result result = dmSound::Initialize(0, &params);
    g_LoopbackFailOpen = false;
    ASSERT_EQ(dmSound::RESULT_INIT_ERROR, result);

    dmSound::RequestDeviceReset();
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    ASSERT_EQ((LoopbackDevice*)0, g_LoopbackDevice);

    dmhash_t group = dmHashString64("effects");
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::AddGroup("effects"));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupGain(group, 0.5f));
    float left, right;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupRMS(group, 0.1f, &left, &right));
    ASSERT_EQ(0.0f, left);
    ASSERT_EQ(0.0f, right);

    dmSound::HSoundData data;
    dmSound::HSoundInstance instance;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_44100_11025_WAV, MONO_TONE_440_44100_11025_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &data, 0));
    ASSERT_EQ(dmSound::RESULT_DEVICE_NOT_FOUND, dmSound::NewSoundInstance(data, &instance));
    ASSERT_EQ((dmSound::HSoundInstance)0, instance);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
    float gain;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(group, &gain));
    ASSERT_EQ(0.5f, gain);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetInstanceGroup(instance, group));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
    for (int i = 0; i <= LOOPBACK_DEVICE_PROCESS_TIME; ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    }

    ASSERT_GT(g_LoopbackDevice->m_TotalBuffersQueued, 0u);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Stop(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// Verifies the unsigned PCM8 midpoint survives decoding and mixing as silence.
TEST(SoundSdk, UnsignedPCM8Silence)
{
    uint8_t wav[44 + 520] = {
        'R', 'I', 'F', 'F', 0x2c, 0x02, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
        0x44, 0xac, 0, 0, 0x44, 0xac, 0, 0, 1, 0, 8, 0,
        'd', 'a', 't', 'a', 0x08, 0x02, 0, 0
    };
    memset(wav + 44, 0x80, sizeof(wav) - 44);

    const dmSound::DSPImplType implementations[] = { dmSound::DSPIMPL_TYPE_CPU, dmSound::DSPIMPL_TYPE_DEFAULT };
    for (uint32_t channels = 1; channels <= 2; ++channels)
    {
        uint32_t byte_rate = 44100 * channels;
        wav[22] = channels;
        wav[28] = byte_rate & 0xff;
        wav[29] = (byte_rate >> 8) & 0xff;
        wav[30] = byte_rate >> 16;
        wav[32] = channels;

        for (uint32_t i = 0; i < sizeof(implementations) / sizeof(implementations[0]); ++i)
        {
            dmSound::InitializeParams params;
            params.m_OutputDevice = "loopback";
            params.m_FrameCount = 257;
            params.m_UseThread = false;
            params.m_DSPImplementation = implementations[i];
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

            dmSound::HSoundData data = 0;
            dmSound::HSoundInstance instance = 0;
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(wav, sizeof(wav), dmSound::SOUND_DATA_TYPE_WAV, &data, dmHashString64("pcm8_silence")));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
            for (uint32_t update = 0; update < 32 && dmSound::IsPlaying(instance); ++update)
            {
                ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
            }

            EXPECT_FALSE(dmSound::IsPlaying(instance));
            EXPECT_GT(g_LoopbackDevice->m_AllOutput.Size(), 0U);
            uint16_t nonzero_bits = 0;
            for (uint32_t sample = 0; sample < g_LoopbackDevice->m_AllOutput.Size(); ++sample)
            {
                nonzero_bits |= (uint16_t)g_LoopbackDevice->m_AllOutput[sample];
            }

            EXPECT_EQ(0U, nonzero_bits);
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
        }
    }
}

static void SetTestMute(dmSound::HSoundInstance instance, uint32_t mode, bool muted)
{
    if (mode == 1)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(muted ? 0.0f : 1.0f, 0, 0, 0)));
    }
    else if (mode == 2)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(dmHashString64("muted_test"), muted));
    }
    else if (mode == 3)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(dmHashString64("master"), muted));
    }
}

// Muted mono/stereo voices must loop, pause at speed zero, resume and finish at the audible cursor.
TEST(SoundSdk, MutedPlaybackPreservesTimeline)
{
    const unsigned char* wavs[] = { MONO_TONE_440_22050_5512_WAV, STEREO_TONE_440_96000_24000_WAV };
    const uint32_t sizes[] = { MONO_TONE_440_22050_5512_WAV_SIZE, STEREO_TONE_440_96000_24000_WAV_SIZE };
    for (uint32_t wav = 0; wav < 2; ++wav)
    {
        int64_t positions[2048];
        dmArray<int16_t> reference_output;
        uint32_t reference_steps = 0;
        for (uint32_t mode = 0; mode < 4; ++mode)
        {
            dmSound::InitializeParams params;
            params.m_OutputDevice = "loopback";
            params.m_FrameCount = 257;
            params.m_UseThread = false;
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::AddGroup("muted_test"));
            dmSound::HSoundData data = 0;
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(wavs[wav], sizes[wav], dmSound::SOUND_DATA_TYPE_WAV, &data, dmHashString64("muted_timeline")));
            dmSound::HSoundInstance instance = 0;
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(data, &instance));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetInstanceGroup(instance, "muted_test"));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetLooping(instance, true, 1));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(0.37f, 0, 0, 0)));
            SetTestMute(instance, mode, true);
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));
            uint32_t step = 0;
            uint32_t loops = 0;
            uint32_t resumed_samples = 0;
            int64_t previous_position = 0;
            while (dmSound::IsPlaying(instance))
            {
                ASSERT_LT(step, 2048U);
                if (step == 8 || step == 12 || step == 64)
                {
                    float speed = step == 8 ? 0.0f : (step == 12 ? 2.25f : 1.0f);
                    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(speed, 0, 0, 0)));
                }

                if (step == 80 || step == 120)
                {
                    SetTestMute(instance, mode, step == 120);
                }

                uint32_t previous_output = g_LoopbackDevice->m_AllOutput.Size();
                ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
                int64_t position = dmSound::GetInternalPos(instance);
                if (position < previous_position)
                {
                    ++loops;
                }

                previous_position = position;
                if (mode == 0)
                {
                    positions[step] = position;
                }
                else
                {
                    ASSERT_LT(step, reference_steps);
                    ASSERT_EQ(positions[step], position);
                    // Allow the existing gain ramp and retained silent FIR samples to finish.
                    if (step >= 96 && step < 120)
                    {
                        for (uint32_t i = previous_output; i < g_LoopbackDevice->m_AllOutput.Size(); ++i)
                        {
                            ASSERT_LT(i, reference_output.Size());
                            ASSERT_EQ(reference_output[i], g_LoopbackDevice->m_AllOutput[i]);
                            ++resumed_samples;
                        }
                    }

                    if (step < 80 || step >= 136)
                    {
                        for (uint32_t i = previous_output; i < g_LoopbackDevice->m_AllOutput.Size(); ++i)
                        {
                            ASSERT_EQ(0, g_LoopbackDevice->m_AllOutput[i]);
                        }
                    }
                }

                if (step >= 8 && step < 12)
                {
                    ASSERT_EQ(positions[7], position);
                }

                ++step;
            }

            ASSERT_EQ(1U, loops);

            if (mode == 0)
            {
                reference_steps = step;
                reference_output.SetCapacity(g_LoopbackDevice->m_AllOutput.Size());
                reference_output.PushArray(g_LoopbackDevice->m_AllOutput.Begin(), g_LoopbackDevice->m_AllOutput.Size());
            }
            else
            {
                ASSERT_EQ(reference_steps, step);
                ASSERT_GT(resumed_samples, 0U);
            }

            ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(data));
            ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
        }
    }
}

#endif

TEST(SoundSdk, HighSpeedPlaybackCompletes)
{
    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 2048;
    params.m_UseThread = false;

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

    dmSound::HSoundData sd = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(STEREO_TONE_440_96000_24000_WAV, STEREO_TONE_440_96000_24000_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &sd, dmHashString64("high_speed_wav")));

    dmSound::HSoundInstance instance = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(instance, dmSound::PARAMETER_SPEED, dmVMath::Vector4(5.0f, 0.0f, 0.0f, 0.0f)));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(instance));

    for (uint32_t i = 0; i < 256 && dmSound::IsPlaying(instance); ++i)
    {
        ASSERT_EQ(dmSound::RESULT_OK, dmSound::Update());
    }
    ASSERT_FALSE(dmSound::IsPlaying(instance));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(instance));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(sd));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

// New tests for start_time/start_frame offset support

TEST(SoundStartOffset, FrameIndependentOfSpeed)
{
    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 2048;
    params.m_UseThread = false;

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

    dmSound::HSoundData sd = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_44100_88200_WAV, MONO_TONE_440_44100_88200_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &sd, dmHashString64("startoffset_wav")));

    dmSound::HSoundInstance a = 0, b = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &a));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &b));

    // Different speeds should not affect starting offset
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(a, dmSound::PARAMETER_SPEED, dmVMath::Vector4(0.5f,0,0,0)));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(b, dmSound::PARAMETER_SPEED, dmVMath::Vector4(2.0f,0,0,0)));

    const uint32_t start_frame = 22050; // 0.5 seconds @ 44100
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartFrame(a, start_frame));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartFrame(b, start_frame));

    int64_t posa = dmSound::GetInternalPos(a);
    int64_t posb = dmSound::GetInternalPos(b);

    ASSERT_EQ((int64_t)start_frame, posa);
    ASSERT_EQ((int64_t)start_frame, posb);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(a));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(b));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(sd));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundStartOffset, TimeIndependentOfSpeed)
{
    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 2048;
    params.m_UseThread = false;

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

    dmSound::HSoundData sd = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_44100_88200_WAV, MONO_TONE_440_44100_88200_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &sd, dmHashString64("startoffset_time_wav")));

    dmSound::HSoundInstance a = 0, b = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &a));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &b));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(a, dmSound::PARAMETER_SPEED, dmVMath::Vector4(0.5f,0,0,0)));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetParameter(b, dmSound::PARAMETER_SPEED, dmVMath::Vector4(2.0f,0,0,0)));

    const float start_time = 0.5f; // 0.5 seconds @ 44100 -> 22050 frames
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartTime(a, start_time));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartTime(b, start_time));

    int64_t posa = dmSound::GetInternalPos(a);
    int64_t posb = dmSound::GetInternalPos(b);

    ASSERT_EQ(22050, posa);
    ASSERT_EQ(22050, posb);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(a));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(b));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(sd));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundStartOffset, BeyondLengthCompletes)
{
    dmSound::InitializeParams params;
    params.m_MaxBuffers = MAX_BUFFERS;
    params.m_MaxSources = MAX_SOURCES;
    params.m_OutputDevice = "loopback";
    params.m_FrameCount = 2048;
    params.m_UseThread = false;

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(0, &params));

    dmSound::HSoundData sd = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundData(MONO_TONE_440_44100_11025_WAV, MONO_TONE_440_44100_11025_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, &sd, dmHashString64("startoffset_beyond_wav")));

    dmSound::HSoundInstance inst = 0;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::NewSoundInstance(sd, &inst));

    // Set start offset well beyond the clip length
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetStartFrame(inst, 20000));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Play(inst));

    // Run a few updates; instance should quickly end
    for (int i = 0; i < 8; ++i)
    {
        dmSound::Update();
    }
    ASSERT_FALSE(dmSound::IsPlaying(inst));

    // Ensure no error log on delete
    dmSound::Stop(inst);
    // Ensure no error log on delete
    dmSound::Stop(inst);
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundInstance(inst));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::DeleteSoundData(sd));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

#if !defined(GITHUB_CI) || (defined(GITHUB_CI) && !defined(WIN32))
class dmSoundTestStartTimePlayTest : public dmSoundTest
{
};

TEST_P(dmSoundTestStartTimePlayTest, StartTime)
{
    TestParams params = GetParam();
    dmSound::Result r;
    dmSound::HSoundData sd = 0;
    dmSound::NewSoundData(params.m_Sound, params.m_SoundSize, params.m_Type, &sd, 1234);

    dmSound::HSoundInstance instance = 0;
    r = dmSound::NewSoundInstance(sd, &instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);
    ASSERT_NE((dmSound::HSoundInstance) 0, instance);

    // Start at 1.585 seconds
    r = dmSound::SetStartTime(instance, 1.618f);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::SetParameter(instance, dmSound::PARAMETER_GAIN, dmVMath::Vector4(0.8f,0,0,0));
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::Play(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    float duration = SoundTestPlaybackDuration(params, 0.5f);
    uint64_t tstart = dmTime::GetMonotonicTime();
    bool playing = false;
    do {
        r = dmSound::Update();
        ASSERT_EQ(dmSound::RESULT_OK, r);

        uint64_t tend = dmTime::GetMonotonicTime();
        float elapsed = (tend - tstart) / 1000000.0f;
        playing = elapsed <= duration && dmSound::IsPlaying(instance);
    } while (playing);

    if (dmSound::IsPlaying(instance))
    {
        r = dmSound::Stop(instance);
        ASSERT_EQ(dmSound::RESULT_OK, r);
    }

    r = dmSound::DeleteSoundInstance(instance);
    ASSERT_EQ(dmSound::RESULT_OK, r);

    r = dmSound::DeleteSoundData(sd);
    ASSERT_EQ(dmSound::RESULT_OK, r);
}

const TestParams params_starttime_play_test[] = {
    TestParams("default", MONO_RESAMPLE_FRAMECOUNT_16000_OGG, MONO_RESAMPLE_FRAMECOUNT_16000_OGG_SIZE, dmSound::SOUND_DATA_TYPE_OGG_VORBIS, 0, 0, 0, 2048, 1),
    TestParams("default", MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV, MONO_RESAMPLE_FRAMECOUNT_16000_ADPCM_WAV_SIZE, dmSound::SOUND_DATA_TYPE_WAV, 0, 0, 0, 2048, 1),
};
INSTANTIATE_TEST_CASE_P(dmSoundTestStartTimePlayTest, dmSoundTestStartTimePlayTest, jc_test_values_in(params_starttime_play_test));
#endif

TEST(SoundSdk, MasterMuteSilencesWithoutChangingGain)
{
    dmSound::InitializeParams params;
    dmSound::SetDefaultInitializeParams(&params);
    params.m_FrameCount   = 2048;
    params.m_UseThread    = false;
    params.m_OutputDevice = "loopback";

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(nullptr, &params));

    const dmhash_t master_hash = dmHashString64("master");
    float master_gain = 0.0f;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(master_hash, &master_gain));
    EXPECT_NEAR(1.0f, master_gain, 1e-6f);
    EXPECT_FALSE(dmSound::IsGroupMuted(master_hash));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(master_hash, true));
    EXPECT_TRUE(dmSound::IsGroupMuted(master_hash));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(master_hash, &master_gain));
    EXPECT_NEAR(1.0f, master_gain, 1e-6f);

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::ToggleGroupMute(master_hash));
    EXPECT_FALSE(dmSound::IsGroupMuted(master_hash));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(master_hash, &master_gain));
    EXPECT_NEAR(1.0f, master_gain, 1e-6f);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundSdk, MasterMuteRestoresPreviousGain)
{
    dmSound::InitializeParams params;
    dmSound::SetDefaultInitializeParams(&params);
    params.m_FrameCount   = 2048;
    params.m_UseThread    = false;
    params.m_OutputDevice = "loopback";

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(nullptr, &params));

    const dmhash_t master_hash = dmHashString64("master");
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupGain(master_hash, 0.35f));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(master_hash, true));
    EXPECT_TRUE(dmSound::IsGroupMuted(master_hash));
    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(master_hash, false));
    EXPECT_FALSE(dmSound::IsGroupMuted(master_hash));

    float master_gain = 0.0f;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(master_hash, &master_gain));
    EXPECT_NEAR(0.35f, master_gain, 1e-6f);

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundSdk, GroupMuteSilencesWithoutChangingGain)
{
    dmSound::InitializeParams params;
    dmSound::SetDefaultInitializeParams(&params);
    params.m_FrameCount   = 2048;
    params.m_UseThread    = false;
    params.m_OutputDevice = "loopback";

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(nullptr, &params));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::AddGroup("ads"));
    const dmhash_t group_hash = dmHashString64("ads");
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupGain(group_hash, 0.25f));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(group_hash, true));
    float gain = 1.0f;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(group_hash, &gain));
    EXPECT_NEAR(0.25f, gain, 1e-6f);
    EXPECT_TRUE(dmSound::IsGroupMuted(group_hash));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(group_hash, false));
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(group_hash, &gain));
    EXPECT_NEAR(0.25f, gain, 1e-6f);
    EXPECT_FALSE(dmSound::IsGroupMuted(group_hash));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundSdk, GroupMuteDefaultsToUnityGainWhenMuted)
{
    dmSound::InitializeParams params;
    dmSound::SetDefaultInitializeParams(&params);
    params.m_FrameCount   = 2048;
    params.m_UseThread    = false;
    params.m_OutputDevice = "loopback";

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(nullptr, &params));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::AddGroup("ui"));
    const dmhash_t group_hash = dmHashString64("ui");
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::SetGroupGain(group_hash, 0.0f));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::SetGroupMute(group_hash, false));
    float gain = 0.0f;
    ASSERT_EQ(dmSound::RESULT_OK, dmSound::GetGroupGain(group_hash, &gain));
    EXPECT_NEAR(0.0f, gain, 1e-6f);
    EXPECT_FALSE(dmSound::IsGroupMuted(group_hash));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

TEST(SoundSdk, GroupToggleMute)
{
    dmSound::InitializeParams params;
    dmSound::SetDefaultInitializeParams(&params);
    params.m_FrameCount   = 2048;
    params.m_UseThread    = false;
    params.m_OutputDevice = "loopback";

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Initialize(nullptr, &params));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::AddGroup("amb"));
    const dmhash_t group_hash = dmHashString64("amb");

    EXPECT_FALSE(dmSound::IsGroupMuted(group_hash));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::ToggleGroupMute(group_hash));
    EXPECT_TRUE(dmSound::IsGroupMuted(group_hash));

    EXPECT_EQ(dmSound::RESULT_OK, dmSound::ToggleGroupMute(group_hash));
    EXPECT_FALSE(dmSound::IsGroupMuted(group_hash));

    const dmhash_t missing_hash = dmHashString64("missing-group");
    EXPECT_EQ(dmSound::RESULT_NO_SUCH_GROUP, dmSound::ToggleGroupMute(missing_hash));
    EXPECT_FALSE(dmSound::IsGroupMuted(missing_hash));

    ASSERT_EQ(dmSound::RESULT_OK, dmSound::Finalize());
}

int main(int argc, char **argv)
{
    dmExportedSymbols();

#if defined(__EMSCRIPTEN__)
    bool has_filter = false;
    for (int i = 1; i < argc; ++i)
    {
        if (strncmp(argv[i], "--test-filter=", 14) == 0 || strcmp(argv[i], "--test-filter") == 0 ||
            strncmp(argv[i], "--filter=", 9) == 0)
        {
            has_filter = true;
            break;
        }
    }

    // The Wasm runner has no Web Audio device. Default to the loopback tests.
    char test_filter[] = "--test-filter=SoundSdk.*";
    dmArray<char*> loopback_argv;
    if (!has_filter)
    {
        loopback_argv.SetCapacity(argc + 2);
        loopback_argv.PushArray(argv, argc);
        loopback_argv.Push(test_filter);
        loopback_argv.Push(0);
        argv = loopback_argv.Begin();
        ++argc;
    }

#else
    dmSound::SoundDataType sound_type;
    const char* sound_file = FindSoundFile(argc, argv, &sound_type);
    if (sound_file)
    {
        return PlaySound(sound_file, sound_type);
    }

#endif

    jc_test_init(&argc, argv);
    return jc_test_run_all();
}
