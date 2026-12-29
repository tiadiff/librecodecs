// Formats for which FFmpeg needs our corrections, with files that are made here.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "support/media.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace lctest
{
namespace
{

constexpr int64_t kSecond = 10'000'000;

using Bytes = std::vector<uint8_t>;

std::unique_ptr<lc::Demuxer> Open(const Bytes& file, const wchar_t* name)
{
    auto demuxer = std::make_unique<lc::Demuxer>(lc::InputStream::Create(StreamFromMemory(file).get()), name);
    for (size_t i = 0; i < demuxer->Streams().size(); ++i)
    {
        demuxer->Select(i, true);
    }
    return demuxer;
}

void Append(Bytes& file, uint32_t number, int size)
{
    for (int i = 0; i < size; ++i)
    {
        file.push_back(static_cast<uint8_t>(number >> (8 * i)));
    }
}

// Shorten writes a number as its upper part, that many zeros and a one, and the bits of the lower part.
class ShortenWriter
{
public:
    explicit ShortenWriter(Bytes& file) : m_file(file) {}

    void Bits(uint32_t number, int count)
    {
        for (int i = count - 1; i >= 0; --i)
        {
            m_byte = static_cast<uint8_t>(m_byte << 1 | (number >> i & 1));
            if (++m_count == 8)
            {
                m_file.push_back(m_byte);
                m_count = 0;
            }
        }
    }

    void Unsigned(uint32_t number, int lower)
    {
        for (uint32_t i = 0; i < number >> lower; ++i)
        {
            Bits(0, 1);
        }
        Bits(1, 1);
        Bits(number, lower);
    }

    void Signed(int32_t number, int lower)
    {
        Unsigned(number < 0 ? static_cast<uint32_t>(~number) << 1 | 1 : static_cast<uint32_t>(number) << 1, lower + 1);
    }

    // How many bits the lower part has comes first.
    void Header(uint32_t number)
    {
        const int lower = std::max(0, static_cast<int>(std::bit_width(number)) - 1);
        Unsigned(static_cast<uint32_t>(lower), 2);
        Unsigned(number, lower);
    }

    void Finish()
    {
        while (m_count != 0)
        {
            Bits(0, 1);
        }
        m_file.resize(m_file.size() + 8);
    }

private:
    Bytes& m_file;
    uint8_t m_byte = 0;
    int m_count = 0;
};

constexpr int kRate = 44100;
constexpr size_t kChannels = 2;
constexpr size_t kBlock = 256;

std::vector<int16_t> MakeMusic(size_t blocks)
{
    std::vector<int16_t> music(blocks * kBlock * kChannels);
    for (size_t i = 0; i < music.size(); ++i)
    {
        const double time = static_cast<double>(i / kChannels) / kRate;
        const double tone = i % kChannels == 0 ? 440 : 330;
        music[i] = static_cast<int16_t>(std::lround(8000 * std::sin(2 * std::numbers::pi * tone * time)));
    }
    return music;
}

Bytes MakeShorten(const std::vector<int16_t>& music)
{
    constexpr int kStereo16 = 5; // the type of the samples
    constexpr int kVerbatim = 9;
    constexpr int kDifference = 1;
    constexpr int kQuit = 4;
    const auto size = static_cast<uint32_t>(music.size() * sizeof(int16_t));

    Bytes wave{'R', 'I', 'F', 'F'};
    Append(wave, size + 36, 4);
    wave.insert(wave.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, kChannels, 0});
    Append(wave, kRate, 4);
    Append(wave, kRate * kChannels * 2, 4);
    wave.insert(wave.end(), {kChannels * 2, 0, 16, 0, 'd', 'a', 't', 'a'});
    Append(wave, size, 4);

    Bytes file{'a', 'j', 'k', 'g', 2};
    ShortenWriter writer(file);
    for (const uint32_t number : {uint32_t{kStereo16}, uint32_t{kChannels}, uint32_t{kBlock}, 0u, 0u, 0u})
    {
        writer.Header(number);
    }
    writer.Unsigned(kVerbatim, 2);
    writer.Unsigned(static_cast<uint32_t>(wave.size()), 5);
    for (const uint8_t byte : wave)
    {
        writer.Unsigned(byte, 8);
    }
    constexpr int kLower = 7;
    for (size_t block = 0; block < music.size(); block += kBlock * kChannels)
    {
        for (size_t channel = 0; channel < kChannels; ++channel)
        {
            writer.Unsigned(kDifference, 2);
            writer.Unsigned(kLower, 3);
            for (size_t i = block + channel; i < block + kBlock * kChannels; i += kChannels)
            {
                writer.Signed(music[i] - (i >= kChannels ? music[i - kChannels] : 0), kLower);
            }
        }
    }
    writer.Unsigned(kQuit, 2);
    writer.Finish();
    return file;
}

// Nothing in these files says where a moment is, or how long they are. So they are decoded while they are read.
TEST(ShortenFile, HasALengthAndJumps)
{
    const std::vector<int16_t> music = MakeMusic(400);
    const Bytes file = MakeShorten(music);
    const std::span sound(reinterpret_cast<const uint8_t*>(music.data()), music.size() * sizeof(int16_t));
    const double seconds = static_cast<double>(music.size() / kChannels) / kRate;
    const auto demuxer = Open(file, L"music.shn");
    ASSERT_EQ(demuxer->Streams().size(), 1u);
    EXPECT_NEAR(static_cast<double>(demuxer->Duration()) / kSecond, seconds, 0.0001);
    ASSERT_TRUE(demuxer->CanSeek());

    Bytes read;
    while (const auto unit = demuxer->Read())
    {
        read.insert(read.end(), unit->packet->data, unit->packet->data + unit->packet->size);
    }
    EXPECT_TRUE(std::ranges::equal(read, sound)) << read.size() << " of " << sound.size() << " bytes";
    for (const double target : {1.2, 0.3, 2.0, 0.0})
    {
        demuxer->Seek(static_cast<int64_t>(target * kSecond));
        const auto unit = demuxer->Read();
        ASSERT_TRUE(unit) << target;
        const double time = static_cast<double>(unit->packet->pts) / kSecond;
        EXPECT_LE(time, target + 0.0001);
        EXPECT_GT(time, target - 0.05);
        const auto place = static_cast<size_t>(std::lround(time * kRate)) * kChannels * sizeof(int16_t);
        ASSERT_LE(place + static_cast<size_t>(unit->packet->size), sound.size());
        EXPECT_TRUE(std::equal(unit->packet->data, unit->packet->data + unit->packet->size, sound.begin() + place));
    }
}

TEST(ShortenFile, MayBeIncomplete)
{
    const std::vector<int16_t> music = MakeMusic(100);
    const Bytes file = MakeShorten(music);
    for (const size_t part : {1, 4, 9})
    {
        const Bytes beginning(file.begin(), file.begin() + static_cast<ptrdiff_t>(file.size() * part / 10));
        size_t size = 0;
        try
        {
            const auto demuxer = Open(beginning, L"music.shn");
            while (const auto unit = demuxer->Read())
            {
                size += static_cast<size_t>(unit->packet->size);
            }
        }
        catch (const wil::ResultException&)
        {
        }
        EXPECT_LT(size, music.size() * sizeof(int16_t));
        EXPECT_TRUE(part < 4 || size > 0) << part;
    }
}

// The films of the first PlayStation follow the disc, of which it reads 150 sectors in a second. FFmpeg believed that
// all of them have 15 pictures in a second. Those with 30 were half as fast as their sound.
TEST(PlayStationFilm, IsAsFastAsTheDisc)
{
    constexpr size_t kSector = 2352;
    constexpr int kPictures = 40;
    for (const int distance : {5, 10}) // from one picture to the next, with one sector of sound in between
    {
        Bytes file;
        for (int sector = 0; sector < kPictures * distance; ++sector)
        {
            const int part = sector % distance;
            const bool isSound = part == distance - 1;
            const size_t begin = file.size();
            Append(file, 0xffffff00, 4);
            Append(file, 0xffffffff, 4);
            Append(file, 0x00ffffff, 4);
            Append(file, 0x02000000, 4); // where it is on the disc, and that it is of the second kind
            for (int i = 0; i < 2; ++i)
            {
                file.insert(file.end(),
                            {1, 0, static_cast<uint8_t>(isSound ? 0x64 : 0x48), static_cast<uint8_t>(isSound ? 1 : 0)});
            }
            if (!isSound)
            {
                Append(file, 0x80010160, 4);
                Append(file, static_cast<uint32_t>(part), 2);
                Append(file, static_cast<uint32_t>(distance - 1), 2);
                Append(file, static_cast<uint32_t>(sector / distance + 1), 4);
                Append(file, 2016, 4);
                Append(file, 320, 2);
                Append(file, 240, 2);
            }
            file.resize(begin + kSector);
        }
        const auto demuxer = Open(file, L"film.str");
        std::vector<int64_t> times;
        while (const auto unit = demuxer->Read())
        {
            if (demuxer->Streams()[unit->stream].kind == lc::MediaKind::Video)
            {
                times.push_back(unit->packet->pts);
            }
        }
        ASSERT_EQ(times.size(), static_cast<size_t>(kPictures)) << distance;
        const double seconds = static_cast<double>(times.back() - times.front()) / kSecond;
        EXPECT_NEAR(seconds, static_cast<double>((kPictures - 1) * distance) / 150, 0.001) << distance;
    }
}

} // namespace
} // namespace lctest
