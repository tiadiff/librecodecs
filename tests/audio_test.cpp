// Decodes test tones and checks that every channel has the right one, at the right loudness and time.

#include "pch.h"

#include "codecs/codec_table.h"
#include "common/guids.h"
#include "common/input_stream.h"
#include "support/media.h"

#include <gtest/gtest.h>
#include <propvarutil.h>

#include <cmath>
#include <numbers>

namespace lctest
{
namespace
{

struct SoundCase
{
    const char* file;
    bool isSurround;
    UINT32 channelMask;
    double lowFrequencyAmplitude = 0.2; // some encoders change this channel
    bool ourSource = true;
};

constexpr UINT32 kSide51 = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
                           SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT;
constexpr UINT32 kBack51 = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY |
                           SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
constexpr UINT32 kMono = SPEAKER_FRONT_CENTER;

// The tones that generate.ps1 puts on the channels, in the order of Windows.
constexpr double kSurroundTones[] = {220, 330, 440, 60, 550, 660};
constexpr double kSurroundAmplitude = 0.2;
constexpr double kTones[] = {440};
constexpr LONGLONG kTicks = 10'000'000; // in a second
constexpr double kAmplitude = 0.125;

const SoundCase kSounds[] = {
    {"ac3-51.ac3", true, kSide51},
    {"ac3-51.mkv", true, kSide51},
    {"eac3-51.mp4", true, kSide51},
    {"eac3-51.mkv", true, kSide51},
    {"dts-51.mkv", true, kSide51, 0.0644},
    {"dts-51.dts", true, kSide51, 0.0644},
    {"truehd-51.mkv", true, kSide51},
    {"opus-51.mkv", true, kBack51},
    {"opus-51.opus", true, kBack51},
    {"vorbis-51.mkv", true, kBack51, 0.237},
    {"vorbis.ogg", false, kMono},
    {"vorbis.mkv", false, kMono},
    {"opus.mkv", false, kMono},
    {"opus.ogg", false, kMono},
    {"wavpack.wv", false, kMono},
    {"tta.tta", false, kMono},
    {"dvd-pcm.mpg", false, kMono},
    {"alac.m4a", false, kMono},
    {"aac-51.flv", true, kBack51},
    {"aac-51-side.mp4", true, kBack51},
    {"aac-51-side.ts", true, kBack51},
    {"flac.flac", false, kMono},
    {"flac-32.flac", false, kMono},
    {"adx.adx", false, kMono},
    {"sbc.sbc", false, kMono},
    {"mlp.mlp", false, kMono},
    {"alac.m4a", false, kMono, 0.2, false},
    {"adpcm.wav", false, kMono, 0.2, false},
};

std::string CaseName(const ::testing::TestParamInfo<SoundCase>& info)
{
    std::string name = info.param.file;
    std::ranges::replace_if(name, [](char c) { return !isalnum(static_cast<unsigned char>(c)); }, '_');
    return info.param.ourSource ? name : name + "_source_of_Windows";
}

std::vector<float> Join(const std::vector<wil::com_ptr<IMFSample>>& samples)
{
    std::vector<float> result;
    for (const auto& sample : samples)
    {
        const std::vector<uint8_t> data = Contents(sample.get());
        const auto* values = reinterpret_cast<const float*>(data.data());
        result.insert(result.end(), values, values + data.size() / sizeof(float));
    }
    return result;
}

// The amplitude of one frequency in one channel.
double Amplitude(const std::vector<float>& samples, size_t channel, size_t channels, double frequency,
                 double sampleRate)
{
    // The ends are left out: codecs fade in, and padding follows the last frame.
    const size_t frames = samples.size() / channels;
    const size_t first = frames / 10;
    const size_t count = frames * 8 / 10;
    double real = 0;
    double imaginary = 0;
    for (size_t i = 0; i < count; ++i)
    {
        // A window keeps neighbouring tones from leaking into the result.
        const double window = 1 - std::cos(2 * std::numbers::pi * static_cast<double>(i) / static_cast<double>(count));
        const double phase = 2 * std::numbers::pi * frequency * static_cast<double>(i) / sampleRate;
        const double value = samples[(first + i) * channels + channel] * window;
        real += value * std::cos(phase);
        imaginary += value * std::sin(phase);
    }
    return 2 * std::hypot(real, imaginary) / static_cast<double>(count);
}

class SoundFile : public ::testing::TestWithParam<SoundCase>
{
};

// Windows has decoders for some of the formats, so ours is called directly.
TEST_P(SoundFile, HasTheRightToneOnEveryChannel)
{
    const SoundCase& test = GetParam();
    const auto reader = OpenReader(MediaPath(test.file), {.ourSource = test.ourSource});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    EXPECT_EQ(MFGetAttributeUINT32(stream.type.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0), 48000u);
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                           MFAudioFormat_Float);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    ASSERT_FALSE(runner.samples.empty());

    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(runner.Transform()->GetOutputCurrentType(0, &type));
    const std::span<const double> tones = test.isSurround ? std::span<const double>(kSurroundTones) : kTones;
    const UINT32 channels = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0);
    const UINT32 sampleRate = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0);
    ASSERT_EQ(channels, tones.size());
    ASSERT_EQ(sampleRate, 48000u);
    EXPECT_EQ(MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_CHANNEL_MASK, 0), test.channelMask);

    LONGLONG expectedTime = 0;
    for (size_t i = 0; i < runner.samples.size(); ++i)
    {
        LONGLONG time = 0;
        LONGLONG duration = 0;
        ASSERT_HRESULT_SUCCEEDED(runner.samples[i]->GetSampleTime(&time));
        ASSERT_HRESULT_SUCCEEDED(runner.samples[i]->GetSampleDuration(&duration));
        // The first block may be up to a frame late or early, the others follow without a gap.
        ASSERT_LE(std::abs(time - expectedTime), i == 0 ? 220'000 : 1) << "block " << i;
        expectedTime = time + duration;
    }

    const std::vector<float> samples = Join(runner.samples);
    EXPECT_NEAR(static_cast<double>(samples.size()) / channels / sampleRate, 1.0, 0.08) << "seconds";
    for (size_t channel = 0; channel < channels; ++channel)
    {
        const double expected = !test.isSurround ? kAmplitude
                                : channel == 3   ? test.lowFrequencyAmplitude
                                                 : kSurroundAmplitude;
        for (size_t tone = 0; tone < tones.size(); ++tone)
        {
            const double amplitude = Amplitude(samples, channel, channels, tones[tone], sampleRate);
            if (tone == channel)
            {
                EXPECT_NEAR(amplitude, expected, expected * 0.03) << "channel " << channel;
            }
            else
            {
                EXPECT_LT(amplitude, 0.004) << "tone " << tone << " is on channel " << channel;
            }
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Media, SoundFile, ::testing::ValuesIn(kSounds), CaseName);

// Web Media Extensions 1.0.20875.0 gives Windows 10 the media type below but not OpusHead. A speaker
// mask is not a map from compressed streams to speakers. The same packets can have two different valid maps.
TEST(AudioDecoder, UsesTheOpusChannelMapEvenWhenTheSpeakerMaskIsKnown)
{
    const auto reader = OpenReader(MediaPath("opus-51.opus"), {.ourSource = true});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    const auto type = MakeType(MFMediaType_Audio, MFAudioFormat_Opus);
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 6));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_CHANNEL_MASK, kBack51));
    const auto decoder = CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder);
    EXPECT_TRUE(FAILED(decoder->SetInputType(0, type.get(), 0)));

    // RFC 7845 section 5.1.1: the table of family 1 starts at byte 21, with left, centre, right for 5.1.
    UINT8 header[27]{};
    UINT32 size = 0;
    ASSERT_HRESULT_SUCCEEDED(stream.type->GetBlob(MF_MT_USER_DATA, header, sizeof(header), &size));
    ASSERT_EQ(size, sizeof(header));
    ASSERT_EQ(header[18], 1);
    for (const bool swap : {false, true})
    {
        if (swap)
        {
            std::swap(header[21], header[23]);
        }
        ASSERT_HRESULT_SUCCEEDED(type->SetBlob(MF_MT_USER_DATA, header, size));
        TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), type.get(), MFAudioFormat_Float);
        for (const auto& sample : stream.samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
        const auto samples = Join(runner.samples);
        ASSERT_GT(samples.size(), 6u * 40000);
        for (size_t channel = 0; channel < 2; ++channel)
        {
            const size_t tone = swap ? 1 - channel : channel;
            EXPECT_NEAR(Amplitude(samples, channel, 6, kSurroundTones[tone], 48000), kSurroundAmplitude, 0.006);
            EXPECT_LT(Amplitude(samples, channel, 6, kSurroundTones[1 - tone], 48000), 0.004);
        }
    }
}

// A computer with two speakers asks for two channels. What was in front left has to stay on the left.
TEST(AudioDecoder, MixesForTwoSpeakers)
{
    const auto reader = OpenReader(MediaPath("ac3-51.mkv"), {.ourSource = true});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                           MFAudioFormat_Float, 2);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    const std::vector<float> samples = Join(runner.samples);
    const double left = Amplitude(samples, 0, 2, 220, 48000);
    EXPECT_GT(left, 0.05);
    EXPECT_LT(Amplitude(samples, 1, 2, 220, 48000), 0.002);
    EXPECT_NEAR(Amplitude(samples, 1, 2, 330, 48000), left, 0.002);
    // The center is on both sides, a bit quieter.
    EXPECT_NEAR(Amplitude(samples, 0, 2, 440, 48000) / left, 0.707, 0.02);
    EXPECT_NEAR(Amplitude(samples, 1, 2, 440, 48000) / left, 0.707, 0.02);
}

// Windows removes the description in front of every packet and puts it into the type.
TEST(AudioDecoder, UnderstandsDvdsTheWayWindowsReadsThem)
{
    const auto reader = OpenReader(MediaPath("dvd-pcm.mpg"), {.ourSource = true});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    const auto type = MakeType(MFMediaType_Audio, lc::PreferredSubtype(*lc::FindCodec("pcm_dvd")));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));

    TransformRunner complete(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                             MFAudioFormat_Float);
    TransformRunner stripped(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), type.get(), MFAudioFormat_Float);
    for (const auto& sample : stream.samples)
    {
        complete.Send(sample.get());
        const std::vector<uint8_t> data = Contents(sample.get());
        stripped.Send(MakeSample(std::span(data).subspan(3)).get());
    }
    complete.Drain();
    stripped.Drain();
    const std::vector<float> expected = Join(complete.samples);
    EXPECT_GT(expected.size(), 40000u);
    EXPECT_EQ(Join(stripped.samples), expected);
}

// DTS is cut into pieces there that have nothing to do with its frames, and Windows leaves the description of every
// piece in front of it.
TEST(AudioDecoder, UnderstandsDtsFromDvds)
{
    const auto reader = OpenReader(MediaPath("dts-51.mkv"), {.ourSource = true});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    TransformRunner complete(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                             MFAudioFormat_Float);
    TransformRunner inPieces(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                             MFAudioFormat_Float);
    std::vector<uint8_t> data;
    std::vector<size_t> frames; // where they begin
    for (const auto& sample : stream.samples)
    {
        complete.Send(sample.get());
        frames.push_back(data.size());
        std::ranges::copy(Contents(sample.get()), std::back_inserter(data));
    }
    constexpr size_t kPieceSize = 2009;
    for (size_t start = 0; start < data.size(); start += kPieceSize)
    {
        const size_t end = std::min(start + kPieceSize, data.size());
        const auto first = std::ranges::lower_bound(frames, start);
        const auto count = std::ranges::lower_bound(frames, end) - first;
        const size_t position = count > 0 ? *first - start + 1 : 0;
        std::vector<uint8_t> piece{0x88, static_cast<uint8_t>(count), static_cast<uint8_t>(position >> 8),
                                   static_cast<uint8_t>(position)};
        piece.insert(piece.end(), data.begin() + static_cast<ptrdiff_t>(start),
                     data.begin() + static_cast<ptrdiff_t>(end));
        inPieces.Send(MakeSample(piece).get());
    }
    complete.Drain();
    inPieces.Drain();
    const std::vector<float> expected = Join(complete.samples);
    EXPECT_GT(expected.size(), 6u * 40000);
    EXPECT_EQ(Join(inPieces.samples), expected);
}

// The Matroska source of Windows counts only one channel in the bytes per second, and nothing else plays that. Ours
// must not be in the way of all other sound that is not compressed.
TEST(AudioDecoder, OnlyTakesPcmThatIsDescribedWrongly)
{
    const auto type = MakeType(MFMediaType_Audio, MFAudioFormat_PCM);
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 4 * 48000));
    const auto decoder = CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder);
    EXPECT_EQ(decoder->SetInputType(0, type.get(), 0), MF_E_INVALIDMEDIATYPE);

    std::vector<uint8_t> data(4 * 4800);
    for (size_t i = 0; i < data.size(); ++i)
    {
        data[i] = static_cast<uint8_t>(i * 37);
    }
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 2 * 48000));
    TransformRunner runner(decoder, type.get(), MFAudioFormat_PCM);
    runner.Send(MakeSample(data).get());
    runner.Drain();
    std::vector<uint8_t> received;
    for (const auto& sample : runner.samples)
    {
        std::ranges::copy(Contents(sample.get()), std::back_inserter(received));
    }
    EXPECT_EQ(received, data);
}

// In files without a container, every frame of AAC has a header. The source of Windows makes another one of it for the
// type, which is not valid with eight channels.
TEST(AudioDecoder, UnderstandsAacWithItsOwnHeaders)
{
    const auto reader = OpenReader(MediaPath("aac-71.aac"));
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                           MFAudioFormat_Float);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    wil::com_ptr<IMFMediaType> type;
    ASSERT_HRESULT_SUCCEEDED(runner.Transform()->GetOutputCurrentType(0, &type));
    EXPECT_EQ(MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0), 8u);
    EXPECT_NEAR(static_cast<double>(Join(runner.samples).size()) / 8 / 48000, 0.2, 0.05) << "seconds";
}

// Programs of Apple add which loudspeakers there are to the headers of their format. FFmpeg delivers these with the box
// they are in, and the name of that is backwards in some old files.
TEST(AudioDecoder, UnderstandsLosslessSoundMadeByApple)
{
    const auto reader = OpenReader(MediaPath("alac.m4a"));
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    UINT32 size = 0;
    ASSERT_HRESULT_SUCCEEDED(stream.type->GetBlobSize(MF_MT_USER_DATA, &size));
    std::vector<uint8_t> headers(size);
    ASSERT_HRESULT_SUCCEEDED(stream.type->GetBlob(MF_MT_USER_DATA, headers.data(), size, nullptr));
    ASSERT_EQ(headers.size(), 24u);
    std::vector<uint8_t> withLoudspeakers = headers;
    withLoudspeakers.insert(withLoudspeakers.end(),
                            {0, 0, 0, 24, 'c', 'h', 'a', 'n', 0, 0, 0, 0, 0, 0x64, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0});
    std::vector<uint8_t> withBox{0, 0, 0, 36, 'a', 'l', 'a', 'c', 0, 0, 0, 0};
    withBox.insert(withBox.end(), headers.begin(), headers.end());
    std::vector<uint8_t> withNameBackwards = withBox;
    std::reverse(withNameBackwards.begin() + 4, withNameBackwards.begin() + 8);
    for (const auto& each : {headers, withLoudspeakers, withBox, withNameBackwards})
    {
        ASSERT_HRESULT_SUCCEEDED(stream.type->SetBlob(MF_MT_USER_DATA, each.data(), static_cast<UINT32>(each.size())));
        TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(),
                               MFAudioFormat_Float);
        for (const auto& sample : stream.samples)
        {
            runner.Send(sample.get());
        }
        runner.Drain();
        EXPECT_NEAR(static_cast<double>(Join(runner.samples).size()) / 48000, 1.0, 0.05) << each.size() << each[4];
    }
}

// FTR records courts, with a frame of AAC for every microphone in each packet, so its decoder has one for AAC inside.
// That one is still busy with what follows a damaged frame when the next one comes. FFmpeg took this for a reason to
// end the whole program.
TEST(AudioDecoder, GoesOnAfterDamagedRecordingsOfCourts)
{
    constexpr size_t kDamaged = 3;
    constexpr size_t kMore = 40;
    GUID subtype = MFAudioFormat_Base;
    subtype.Data1 = 0x0180;
    const auto type = MakeType(MFMediaType_Audio, subtype);
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 1));
    ASSERT_HRESULT_SUCCEEDED(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000));
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), type.get(), MFAudioFormat_Float);

    const auto input = lc::InputStream::Create(OpenFile(MediaPath("aac.ts")).get());
    const auto broadcast = lc::OpenContainer(*input, L"aac.ts");
    ASSERT_GE(avformat_find_stream_info(broadcast.get(), nullptr), 0);
    const lc::PacketPtr packet = lc::AllocatePacket();
    size_t count = 0;
    for (; av_read_frame(broadcast.get(), packet.get()) >= 0; ++count)
    {
        std::vector<uint8_t> frame(packet->data, packet->data + packet->size);
        av_packet_unref(packet.get());
        ASSERT_GT(frame.size(), 7u);
        if (count == kDamaged)
        {
            frame.resize(frame.size() + kMore, 0x55);
            // There are 13 bits in the header for the size.
            frame[3] = static_cast<uint8_t>((frame[3] & 0xfc) | frame.size() >> 11);
            frame[4] = static_cast<uint8_t>(frame.size() >> 3);
            frame[5] = static_cast<uint8_t>((frame[5] & 0x1f) | (frame.size() & 7) << 5);
        }
        runner.Send(MakeSample(frame).get());
    }
    runner.Drain();
    ASSERT_GT(count, kDamaged + 3);
    EXPECT_GT(Join(runner.samples).size(), (count - 3) * 1024) << "in this many packets: " << count;
}

// A second of a file from a certain time on.
Sound Listen(IMFSourceReader* reader, LONGLONG time)
{
    wil::unique_prop_variant position;
    THROW_IF_FAILED(InitPropVariantFromInt64(time, &position));
    THROW_IF_FAILED(reader->SetCurrentPosition(GUID_NULL, position));
    constexpr auto kStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    THROW_IF_FAILED(
        reader->SetCurrentMediaType(kStream, nullptr, MakeType(MFMediaType_Audio, MFAudioFormat_Float).get()));
    wil::com_ptr<IMFMediaType> type;
    THROW_IF_FAILED(reader->GetCurrentMediaType(kStream, &type));
    Sound sound{.sampleRate = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_SAMPLES_PER_SECOND, 0),
                .channels = MFGetAttributeUINT32(type.get(), MF_MT_AUDIO_NUM_CHANNELS, 0)};
    std::vector<wil::com_ptr<IMFSample>> samples;
    DWORD flags = 0;
    for (LONGLONG now = time; now < time + kTicks && (flags & MF_SOURCE_READERF_ENDOFSTREAM) == 0;)
    {
        wil::com_ptr<IMFSample> sample;
        THROW_IF_FAILED(reader->ReadSample(kStream, 0, nullptr, &flags, &now, &sample));
        if (sample)
        {
            samples.push_back(std::move(sample));
        }
    }
    sound.samples = Join(samples);
    return sound;
}

// Notes and the sounds for them, and what the sound chips of consoles have played.
TEST(Music, HasTheRightNotes)
{
    for (const char* file : {"music.mod", "music.vgz", "music.nsf"})
    {
        const Sound sound = Listen(OpenReader(MediaPath(file), {.ourSource = true}).get(), 0);
        ASSERT_EQ(sound.channels, 2u) << file;
        for (const size_t channel : {0, 1})
        {
            EXPECT_GT(Amplitude(sound.samples, channel, 2, 440, sound.sampleRate), 0.1) << file;
            EXPECT_LT(Amplitude(sound.samples, channel, 2, 600, sound.sampleRate), 0.01) << file;
        }
    }
}

// Such a file has all the music of a game. As nobody knows how long the tracks are, each takes 150 seconds, and another
// eight until it has faded out.
TEST(Music, PlaysAllTracks)
{
    const auto reader = OpenReader(MediaPath("music.nsf"), {.ourSource = true});
    wil::unique_prop_variant duration;
    ASSERT_HRESULT_SUCCEEDED(
        reader->GetPresentationAttribute(static_cast<DWORD>(MF_SOURCE_READER_MEDIASOURCE), MF_PD_DURATION, &duration));
    EXPECT_EQ(duration.uhVal.QuadPart, 2u * 158 * kTicks);
    const auto volume = [&](double seconds, double frequency) {
        const Sound sound = Listen(reader.get(), static_cast<LONGLONG>(seconds * kTicks));
        return Amplitude(sound.samples, 0, sound.channels, frequency, sound.sampleRate);
    };
    EXPECT_GT(volume(100, 440), 0.1);
    EXPECT_LT(volume(156.5, 440), 0.02) << "almost silent";
    EXPECT_GT(volume(159, 880), 0.1);
    EXPECT_LT(volume(159, 440), 0.01);
    EXPECT_GT(volume(1, 440), 0.1);
}

TEST(AudioDecoder, DeliversPcm)
{
    const auto reader = OpenReader(MediaPath("wavpack.wv"), {.ourSource = true});
    const CompressedStream stream =
        ReadCompressed(reader.get(), static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM));
    TransformRunner runner(CreateComponent<IMFTransform>(lc::CLSID_AudioDecoder), stream.type.get(), MFAudioFormat_PCM);
    for (const auto& sample : stream.samples)
    {
        runner.Send(sample.get());
    }
    runner.Drain();
    int loudest = 0;
    size_t bytes = 0;
    for (const auto& sample : runner.samples)
    {
        const std::vector<uint8_t> data = Contents(sample.get());
        bytes += data.size();
        for (size_t i = 0; i + 2 <= data.size(); i += 2)
        {
            loudest = std::max(loudest, std::abs(int{static_cast<int16_t>(data[i] | data[i + 1] << 8)}));
        }
    }
    EXPECT_EQ(bytes, 2u * 48000);
    EXPECT_NEAR(loudest, 4096, 2);
}

} // namespace
} // namespace lctest
