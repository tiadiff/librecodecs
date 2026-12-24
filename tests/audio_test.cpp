// Decodes test tones and checks that every channel has the right one, at the right loudness and time.

#include "pch.h"

#include "codecs/codec_table.h"
#include "common/guids.h"
#include "support/media.h"

#include <gtest/gtest.h>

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
