// Files that were put together in a way with which the sources of Windows do not get along.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "support/media.h"

#include <gtest/gtest.h>

extern "C"
{
#include <libavutil/bswap.h>
#include <libavutil/crc.h>
}

namespace lctest
{
namespace
{

constexpr int64_t kSecond = 10'000'000;

using Bytes = std::vector<uint8_t>;

struct Frame
{
    int64_t time = 0;
    bool isKey = false;
    Bytes data;

    bool operator==(const Frame&) const = default;
    friend std::ostream& operator<<(std::ostream& out, const Frame& frame)
    {
        return out << frame.time << (frame.isKey ? " key " : " ") << frame.data.size();
    }
};

std::unique_ptr<lc::Demuxer> Open(const Bytes& file, const wchar_t* name)
{
    auto demuxer = std::make_unique<lc::Demuxer>(lc::InputStream::Create(StreamFromMemory(file).get()), name);
    for (size_t i = 0; i < demuxer->Streams().size(); ++i)
    {
        demuxer->Select(i, true);
    }
    return demuxer;
}

// Everything that comes from now on, by stream.
std::vector<std::vector<Frame>> ReadFrames(lc::Demuxer& demuxer)
{
    std::vector<std::vector<Frame>> frames(demuxer.Streams().size());
    while (const auto unit = demuxer.Read())
    {
        const AVPacket& packet = *unit->packet;
        frames.at(unit->stream)
            .push_back({
                .time = packet.pts != AV_NOPTS_VALUE ? packet.pts : packet.dts,
                .isKey = (packet.flags & AV_PKT_FLAG_KEY) != 0,
                .data = Bytes(packet.data, packet.data + packet.size),
            });
    }
    return frames;
}

std::vector<std::vector<Frame>> ReadFrames(const Bytes& file, const wchar_t* name)
{
    return ReadFrames(*Open(file, name));
}

// All places with a text.
std::vector<size_t> FindAll(const Bytes& file, std::string_view text)
{
    const Bytes wanted(text.begin(), text.end());
    std::vector<size_t> places;
    for (auto place = std::ranges::search(file, wanted).begin(); place != file.end();
         place = std::search(place + 1, file.end(), wanted.begin(), wanted.end()))
    {
        places.push_back(static_cast<size_t>(place - file.begin()));
    }
    return places;
}

Bytes::iterator Find(Bytes& file, std::string_view text, size_t number = 0)
{
    return file.begin() + static_cast<ptrdiff_t>(FindAll(file, text).at(number));
}

void Replace(Bytes& file, std::string_view from, std::string_view to)
{
    for (const size_t place : FindAll(file, from))
    {
        std::ranges::copy(to, file.begin() + static_cast<ptrdiff_t>(place));
    }
}

void Append(Bytes& file, std::string_view text)
{
    file.insert(file.end(), text.begin(), text.end());
}

// The most significant byte comes first.
void Append(Bytes& file, uint64_t number, int size)
{
    for (int i = size - 1; i >= 0; --i)
    {
        file.push_back(static_cast<uint8_t>(number >> (8 * i)));
    }
}

uint32_t ReadNumber(std::span<const uint8_t> file, size_t place, int size)
{
    uint32_t number = 0;
    for (const uint8_t byte : file.subspan(place, static_cast<size_t>(size)))
    {
        number = number << 8 | byte;
    }
    return number;
}

void WriteNumber(Bytes::iterator place, uint32_t number)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        *place++ = static_cast<uint8_t>(number >> shift);
    }
}

// --- AVI -----------------------------------------------------------------------------------------------------------

// The parts of an AVI file have names like 00dc and 01wb. Windows does not see streams that call them something else.
TEST(AviFile, MayHaveNamesOfItsOwn)
{
    const Bytes film = ReadFile(MediaPath("movie.avi"));
    EXPECT_FALSE(IsTaken(film, L"film.avi"));
    const auto expected = ReadFrames(film, L"film.avi");
    ASSERT_EQ(expected.size(), 2u);
    EXPECT_EQ(expected[0].size(), 30u);
    for (const auto& [from, to] : {std::pair{"00dc", "00AC"}, {"01wb", "01AC"}})
    {
        Bytes changed = film;
        Replace(changed, from, to);
        EXPECT_TRUE(IsTaken(changed, L"film.avi")) << to;
        EXPECT_EQ(ReadFrames(changed, L"film.avi"), expected) << to;
    }

    // Everything has the number of the pictures.
    Bytes changed = film;
    Replace(changed, "01wb", "00wb");
    EXPECT_TRUE(IsTaken(changed, L"film.avi"));
    const auto frames = ReadFrames(changed, L"film.avi");
    EXPECT_GE(frames.at(0).size(), expected[0].size());
    EXPECT_GE(frames.at(1).size() + 1, expected[1].size());
}

// In these files the least significant byte comes first.
void Change(Bytes::iterator place, const std::function<uint32_t(uint32_t)>& change)
{
    uint32_t number = 0;
    std::copy_n(place, sizeof(number), reinterpret_cast<uint8_t*>(&number));
    number = change(number);
    std::copy_n(reinterpret_cast<const uint8_t*>(&number), sizeof(number), place);
}

// Players would show nothing at all of a film whose sound nobody knows. It is better to see it without.
TEST(AviFile, MayHaveAnUnknownSound)
{
    Bytes film = ReadFile(MediaPath("movie.avi"));
    const auto format = Find(film, "strf", 1) + 8;
    ASSERT_EQ(format[0], 0x55); // MP3
    format[0] = 0x50;
    format[1] = 0x41;
    EXPECT_TRUE(IsTaken(film, L"film.avi"));
    EXPECT_EQ(Open(film, L"film.avi")->Streams().size(), 1u);
}

// The same with the pictures, and in files of Windows Media.
TEST(WindowsMediaFile, MayHaveUnknownPictures)
{
    Bytes film = ReadFile(MediaPath("movie.wmv"));
    EXPECT_FALSE(IsTaken(film, L"film.wmv"));
    Replace(film, "WMV2", "ABCD");
    EXPECT_TRUE(IsTaken(film, L"film.wmv"));
    EXPECT_EQ(Open(film, L"film.wmv")->Streams().size(), 1u);
}

// The film several times, one after the other, and no index.
Bytes MakeLongAvi(Bytes film, uint8_t times)
{
    const auto multiply = [&](Bytes::iterator place) {
        Change(place, [&](uint32_t number) { return number * times; });
    };
    multiply(Find(film, "avih") + 24);
    multiply(Find(film, "strh") + 40);
    multiply(Find(film, "strh", 1) + 40);
    const auto begin = Find(film, "movi") + 4;
    const auto end = Find(film, "idx1");
    Bytes result(film.begin(), begin);
    const size_t size = result.size() - 8;
    for (int i = 0; i < times; ++i)
    {
        result.insert(result.end(), begin, end);
    }
    Change(result.begin() + static_cast<ptrdiff_t>(size),
           [&](uint32_t) { return static_cast<uint32_t>(result.size() - size - 4); });
    return result;
}

// When there is no index, Windows believes that the film ends where it is damaged.
TEST(AviFile, GoesOnAfterDamage)
{
    constexpr double kDuration = 20.5 * kSecond;
    const Bytes film = MakeLongAvi(ReadFile(MediaPath("movie.avi")), 20);
    EXPECT_FALSE(IsTaken(film, L"film.avi"));
    Bytes damaged = film;
    std::fill_n(Find(damaged, "00dc", 25), 8, uint8_t{0xfe});
    EXPECT_TRUE(IsTaken(damaged, L"film.avi"));
    Bytes withIndex = damaged;
    Append(withIndex, std::string_view("idx1\0\0\0\0", 8));
    EXPECT_FALSE(IsTaken(withIndex, L"film.avi")) << "Windows finds the way itself";
    Bytes damagedAtTheEnd = film;
    std::fill_n(damagedAtTheEnd.end() - 2000, 2000, uint8_t{0xfe});
    EXPECT_FALSE(IsTaken(damagedAtTheEnd, L"film.avi")) << "there is nothing to be gained";

    const auto demuxer = Open(damaged, L"film.avi");
    EXPECT_NEAR(static_cast<double>(demuxer->Duration()), kDuration, 0.5 * kSecond);
    const auto frames = ReadFrames(*demuxer);
    EXPECT_GE(frames.at(0).size(), 598u);
    EXPECT_NEAR(static_cast<double>(frames.at(1).back().time), kDuration, 0.5 * kSecond);
}

Video DecodeRgb(const Bytes& file, const wchar_t* name)
{
    wil::com_ptr<IMFMediaSource> source;
    THROW_IF_FAILED(OpenWithOurSource(StreamFromMemory(file).get(), name, &source));
    const auto shutDown = wil::scope_exit([&] { source->Shutdown(); });
    wil::com_ptr<IMFSourceReader> reader;
    THROW_IF_FAILED(MFCreateSourceReaderFromMediaSource(source.get(), nullptr, &reader));
    return DecodeVideo(reader.get(), MFVideoFormat_RGB32);
}

// Programs that work with four bytes at a time leave some of them empty at the end of every line.
TEST(AviFile, MayHaveLongLines)
{
    Bytes film = ReadFile(MediaPath("yuyv.avi")); // 160 x 90, two bytes for every pixel
    Replace(film, "YUYV", "NV12");
    const auto header = Find(film, "strf") + 8;
    header[4] = 214; // as wide as the data is long
    header[8] = 90;
    EXPECT_TRUE(IsTaken(film, L"film.avi"));
    header[4] = 160;
    header[8] = 120;
    EXPECT_FALSE(IsTaken(film, L"film.avi"));
}

// The colours of the headers do not matter any more when there are others in front of the first picture.
TEST(AviFile, KeepsTheColorsThatCameLast)
{
    constexpr size_t kColors = 256;
    constexpr ptrdiff_t kPalette = 8 + 40;
    const Bytes film = ReadFile(MediaPath("msrle.avi"));
    const Video expected = DecodeRgb(film, L"film.avi");
    ASSERT_EQ(expected.pictures.size(), 4u);

    Bytes changed = film;
    Replace(changed, "idx1", "JUNK");  // the places in it are not right any more
    *(Find(changed, "strh") + 18) = 1; // the colours will change
    Bytes colors;
    Append(colors, "00pc");
    Append(colors, std::string_view("\x04\x04\0\0\0\0\0\0", 8)); // the size, and all colours from the first on
    const auto palette = Find(changed, "strf") + kPalette;
    for (size_t i = 0; i < kColors; ++i)
    {
        const auto color = palette + static_cast<ptrdiff_t>(4 * i);
        colors.insert(colors.end(), {color[2], color[1], color[0], 0});
    }
    std::fill_n(palette, 4 * kColors, uint8_t{0});
    const auto pictures = Find(changed, "movi") + 4;
    Change(pictures - 8, [&](uint32_t size) { return size + static_cast<uint32_t>(colors.size()); });
    changed.insert(pictures, colors.begin(), colors.end());
    const Video actual = DecodeRgb(changed, L"film.avi");
    ASSERT_EQ(actual.pictures.size(), expected.pictures.size());
    for (size_t i = 0; i < actual.pictures.size(); ++i)
    {
        EXPECT_TRUE(actual.pictures[i].data == expected.pictures[i].data) << i;
    }
}

// FFmpeg makes an index of what it has seen, and that is only the beginning.
TEST(AviFile, NeedsNoIndexForJumps)
{
    constexpr int64_t kKeyFrameDistance = kSecond / 3;
    const auto demuxer = Open(MakeLongAvi(ReadFile(MediaPath("movie.avi")), 20), L"film.avi");
    for (const int64_t second : {15, 3, 19})
    {
        demuxer->Seek(second * kSecond);
        std::array<std::optional<Frame>, 2> first;
        while (const auto unit = demuxer->Read())
        {
            const AVPacket& packet = *unit->packet;
            auto& frame = first.at(unit->stream);
            if (!frame)
            {
                frame = Frame{.time = packet.dts, .isKey = (packet.flags & AV_PKT_FLAG_KEY) != 0};
            }
            if (first[0] && first[1])
            {
                break;
            }
        }
        for (const auto& frame : first)
        {
            ASSERT_TRUE(frame);
            EXPECT_TRUE(frame->isKey);
            EXPECT_LE(frame->time, second * kSecond + kSecond / 10);
            EXPECT_GE(frame->time, second * kSecond - kKeyFrameDistance - kSecond / 10);
        }
    }
}

// --- DVDs and Video CDs --------------------------------------------------------------------------------------------

constexpr std::string_view kPrivatePacket("\0\0\1\xbd", 4);
constexpr std::string_view kPicturePacket("\0\0\1\xe0", 4);

// All sounds of a DVD are in one stream. Windows only offers one of them, and may take one kind for another.
TEST(Dvd, MayHaveSeveralSounds)
{
    constexpr size_t kHeaderSize = 9; // and then its last byte says how much more there is
    Bytes film = ReadLongDvd("dvd-pcm.mpg");
    EXPECT_FALSE(IsTaken(film, L"film.vob"));
    const std::vector<size_t> packets = FindAll(film, kPrivatePacket);
    ASSERT_GT(packets.size(), 4u);
    for (size_t i = 0; i < packets.size(); ++i)
    {
        film.at(packets[i] + kHeaderSize + film[packets[i] + kHeaderSize - 1]) = i % 2 == 0 ? 0xa1 : 0xa0;
    }
    EXPECT_TRUE(IsTaken(film, L"film.vob"));
    EXPECT_EQ(Open(film, L"film.vob")->Streams().size(), 2u);
}

// Only the packs have a clock. Windows needs more than one to know how long the film is.
TEST(Dvd, HasMoreThanOnePack)
{
    constexpr std::string_view kPack("\0\0\1\xba", 4);
    Bytes film = ReadLongDvd("mpeg2.mpg");
    EXPECT_FALSE(IsTaken(film, L"film.mpg"));
    const std::vector<size_t> packs = FindAll(film, kPack);
    ASSERT_GT(packs.size(), 5u);
    for (size_t i = 1; i < packs.size(); ++i)
    {
        film[packs[i] + 3] = 0xbe; // this is for something that can be left out
    }
    EXPECT_TRUE(IsTaken(film, L"film.mpg"));
}

// The photos of a Video CD are pictures, too, and may come first.
TEST(VideoCd, HasPhotosAfterTheFilm)
{
    Bytes film = ReadFile(MediaPath("mpeg1.mpg"));
    const auto expected = ReadFrames(film, L"film.mpg");
    ASSERT_EQ(expected.size(), 1u);
    const auto packet = Find(film, kPicturePacket);
    const auto place = packet - film.begin();
    Bytes photo(packet, packet + 6 + ReadNumber(film, static_cast<size_t>(place) + 4, 2));
    photo[3] = 0xe1;
    film.insert(film.begin() + place, photo.begin(), photo.end());
    const auto frames = ReadFrames(film, L"film.mpg");
    ASSERT_EQ(frames.size(), 2u);
    EXPECT_EQ(frames[0].size(), expected[0].size());
}

// --- Sound ---------------------------------------------------------------------------------------------------------

// A WAV file with two channels of 16 bits.
Bytes MakeWave(std::span<const uint8_t> content)
{
    Bytes file;
    const auto append = [&](uint32_t number, int size) {
        for (int i = 0; i < size; ++i)
        {
            file.push_back(static_cast<uint8_t>(number >> (8 * i)));
        }
    };
    Append(file, "RIFF");
    append(static_cast<uint32_t>(content.size()) + 36, 4);
    Append(file, "WAVEfmt ");
    append(16, 4);
    append(1, 2); // uncompressed
    append(2, 2);
    append(48000, 4);
    append(192000, 4);
    append(4, 2);
    append(16, 2);
    Append(file, "data");
    append(static_cast<uint32_t>(content.size()), 4);
    file.insert(file.end(), content.begin(), content.end());
    return file;
}

// Compact discs with DTS look like music, and so do copies of them. Windows plays them as such, which is loud noise.
TEST(WaveFile, MayHaveDtsInside)
{
    const Bytes dts = ReadFile(MediaPath("dts-51.dts"));
    Bytes changed = dts;
    for (size_t i = 0; i + 1 < changed.size(); i += 2)
    {
        std::swap(changed[i], changed[i + 1]);
    }
    Bytes withSilence(10'000);
    withSilence.insert(withSilence.end(), dts.begin(), dts.end());
    for (const Bytes& content : {dts, changed, withSilence})
    {
        const Bytes file = MakeWave(content);
        EXPECT_TRUE(IsTaken(file, L"music.wav"));
        const auto demuxer = Open(file, L"music.wav");
        ASSERT_EQ(demuxer->Streams().size(), 1u);
        EXPECT_EQ(demuxer->Source(0).codecpar->codec_id, AV_CODEC_ID_DTS);
    }

    Bytes music(200'000);
    for (size_t i = 0; i < music.size(); ++i)
    {
        music[i] = static_cast<uint8_t>(i * i / 7);
    }
    EXPECT_FALSE(IsTaken(MakeWave(music), L"music.wav"));
    std::ranges::copy(std::span(dts).first(4), music.begin() + 5000);
    EXPECT_FALSE(IsTaken(MakeWave(music), L"music.wav")) << "one is a coincidence";
    EXPECT_FALSE(IsTaken(ReadFile(MediaPath("adpcm.wav")), L"music.wav"));
}

// Windows believes that there are twice as many numbers with half as many bits.
TEST(WaveFile, MayHaveLongNumbers)
{
    Bytes file = MakeWave(Bytes(96'000));
    const auto format = Find(file, "fmt ") + 8;
    format[0] = 3; // with a floating point
    format[12] = 16;
    format[14] = 64;
    EXPECT_TRUE(IsTaken(file, L"music.wav"));
    format[12] = 8;
    format[14] = 32;
    EXPECT_FALSE(IsTaken(file, L"music.wav"));
}

// In a recording of web radio, the times go on from where the station was.
TEST(OggFile, DoesNotWaitForTheNextPart)
{
    const auto decode = [](const Bytes& file) { return ReadFrames(file, L"radio.ogg").at(0); };
    const Bytes part = ReadFile(MediaPath("vorbis.ogg"));
    const auto once = decode(part);
    ASSERT_GT(once.size(), 20u);

    // The same once more, but with another number for the stream, and a minute later.
    constexpr uint64_t kMinute = 60 * 48000;
    Bytes later = part;
    for (const size_t page : FindAll(part, "OggS"))
    {
        uint64_t time = 0;
        memcpy(&time, later.data() + page + 6, sizeof(time));
        time += time > 0 && time != UINT64_MAX ? kMinute : 0;
        memcpy(later.data() + page + 6, &time, sizeof(time));
        later[page + 14] ^= 0xff;
        const size_t segments = later[page + 26];
        size_t size = 27 + segments;
        for (size_t i = 0; i < segments; ++i)
        {
            size += later[page + 27 + i];
        }
        memset(later.data() + page + 22, 0, 4);
        const uint32_t checksum = av_bswap32(av_crc(av_crc_get_table(AV_CRC_32_IEEE), 0, later.data() + page, size));
        memcpy(later.data() + page + 22, &checksum, sizeof(checksum));
    }
    Bytes file = part;
    file.insert(file.end(), later.begin(), later.end());
    const auto twice = decode(file);
    ASSERT_GT(twice.size(), 2 * once.size() - 3);
    for (size_t i = 1; i < twice.size(); ++i)
    {
        EXPECT_LT(twice[i].time - twice[i - 1].time, kSecond / 5) << i;
    }
}

// --- Matroska ------------------------------------------------------------------------------------------------------

// The second sound is meant for most people, but Windows always plays the first.
TEST(MatroskaFile, StartsWithTheRightSound)
{
    Bytes film = ReadFile(MediaPath("languages.mkv"));
    EXPECT_TRUE(IsTaken(film, L"film.mkv"));
    constexpr std::string_view kIsNotForMost("\x88\x81\0", 3);
    ASSERT_EQ(FindAll(film, kIsNotForMost).size(), 1u);
    Find(film, kIsNotForMost)[2] = 1;
    EXPECT_FALSE(IsTaken(film, L"film.mkv"));
}

// --- QuickTime -----------------------------------------------------------------------------------------------------

// Puts another kind of pictures in front of the one that the first stream of an MP4 file has.
Bytes AddKind(Bytes file, std::string_view name)
{
    constexpr size_t kSize = 86;
    constexpr size_t kHeaderSize = 8;
    Bytes entry;
    Append(entry, kSize, 4);
    Append(entry, name);
    entry.resize(kSize);
    const auto table = static_cast<size_t>(Find(file, "stsd") - file.begin()) - 4;
    for (size_t place = 0; place <= table;)
    {
        const uint32_t size = ReadNumber(file, place, 4);
        const bool isAround = place + size > table;
        if (isAround)
        {
            WriteNumber(file.begin() + static_cast<ptrdiff_t>(place), size + static_cast<uint32_t>(kSize));
        }
        place += isAround ? kHeaderSize : size;
    }
    ++file[table + kHeaderSize + 7];
    file.insert(file.begin() + static_cast<ptrdiff_t>(table + 2 * kHeaderSize), entry.begin(), entry.end());
    const auto kinds = Find(file, "stsc") + 8; // in how many groups of frames there are, and their kinds
    const uint32_t groups = ReadNumber(file, static_cast<size_t>(kinds - file.begin()), 4);
    for (uint32_t i = 0; i < groups; ++i)
    {
        WriteNumber(kinds + 4 + 12 * i + 8, 2);
    }
    return file;
}

// The colours of the first part are not right for the second. Nobody but us knows these formats anyway.
TEST(QuickTimeFile, MayHaveColorsForEveryPart)
{
    const Bytes film = ReadFile(MediaPath("qtrle.mov"));
    EXPECT_FALSE(IsTaken(film, L"film.mov"));
    EXPECT_TRUE(IsTaken(AddKind(film, "rle "), L"film.mov"));
}

// Windows does not show a film that begins with a photo.
TEST(QuickTimeFile, MayBeginWithAPhoto)
{
    const Bytes film = ReadFile(MediaPath("hevc-main.mp4"));
    EXPECT_FALSE(IsTaken(film, L"film.mp4"));
    EXPECT_FALSE(IsTaken(AddKind(film, "hvc1"), L"film.mp4"));
    EXPECT_TRUE(IsTaken(AddKind(film, "jpeg"), L"film.mp4"));
}

// Old programs wrote 255 where 256 would be the full volume. For Windows that is no sound at all.
TEST(QuickTimeFile, MayHaveAlmostTheFullVolume)
{
    Bytes sound = ReadFile(MediaPath("pcm.mov"));
    const auto volume = Find(sound, "tkhd") + 40;
    ASSERT_EQ(volume[0], 1);
    volume[0] = 0;
    EXPECT_FALSE(IsTaken(sound, L"sound.mov")) << "somebody has muted it";
    volume[1] = 0xff;
    EXPECT_TRUE(IsTaken(sound, L"sound.mov"));
}

// Windows plays the sound with the most data, or the last one. That is not the one that people want.
TEST(QuickTimeFile, StartsWithTheRightSound)
{
    const Bytes one = ReadFile(MediaPath("pcm.mov"));
    EXPECT_FALSE(IsTaken(one, L"film.mov"));

    // The same sound once more, as another track.
    Bytes two = one;
    const auto place = [&](Bytes::iterator position) { return static_cast<size_t>(position - two.begin()); };
    const size_t movie = place(Find(two, "moov")) - 4;
    const size_t track = place(Find(two, "trak")) - 4;
    const uint32_t size = ReadNumber(two, track, 4);
    const Bytes copy(two.begin() + static_cast<ptrdiff_t>(track), two.begin() + static_cast<ptrdiff_t>(track + size));
    ASSERT_GT(movie, place(Find(two, "mdat"))) << "otherwise the places of the sound would change";
    two.insert(two.begin() + static_cast<ptrdiff_t>(track + size), copy.begin(), copy.end());
    WriteNumber(two.begin() + static_cast<ptrdiff_t>(movie), ReadNumber(two, movie, 4) + size);
    ++*(Find(two, "tkhd", 1) + 19); // its number
    EXPECT_TRUE(IsTaken(two, L"film.mov"));
    EXPECT_EQ(Open(two, L"film.mov")->Streams().size(), 2u);

    // If the other one has fewer channels, Windows chooses well.
    *(Find(two, "twos", 1) + 21) = 2;
    EXPECT_FALSE(IsTaken(two, L"film.mov"));
}

// Some programs gave every single sample of a sound a time. That many frames would be more than a player can take.
TEST(QuickTimeFile, MayHaveAFrameForEverySample)
{
    Bytes file = ReadFile(MediaPath("pcm.mov"));
    const auto expected = ReadFrames(file, L"sound.mov");
    ASSERT_EQ(expected.size(), 1u);

    // Twice as many units in a second, and two for a sample: FFmpeg does not take that for ordinary sound.
    const auto header = Find(file, "mdhd") + 16;
    const auto times = Find(file, "stts") + 16;
    const auto place = [&](Bytes::iterator number) { return static_cast<size_t>(number - file.begin()); };
    ASSERT_EQ(ReadNumber(file, place(times), 4), 1u);
    WriteNumber(header, 2 * ReadNumber(file, place(header), 4));
    WriteNumber(header + 4, 2 * ReadNumber(file, place(header) + 4, 4));
    WriteNumber(times, 2);
    const auto frames = ReadFrames(file, L"sound.mov");
    ASSERT_EQ(frames.size(), 1u);

    const auto put = [](const std::vector<Frame>& all) {
        Bytes sound;
        for (const Frame& frame : all)
        {
            sound.insert(sound.end(), frame.data.begin(), frame.data.end());
        }
        return sound;
    };
    EXPECT_EQ(put(frames[0]), put(expected[0]));
    EXPECT_LE(frames[0].size(), 25u);
    constexpr double kBytesPerSecond = 2 * 8000;
    double position = 0;
    for (const Frame& frame : frames[0])
    {
        EXPECT_NEAR(static_cast<double>(frame.time), position / kBytesPerSecond * kSecond, 10.0);
        position += static_cast<double>(frame.data.size());
    }
}

// --- RealMedia -----------------------------------------------------------------------------------------------------

struct RealMedia
{
    struct Packet
    {
        uint32_t stream = 0;
        uint32_t time = 0;
        bool isKey = false;
        Bytes data;
    };

    Bytes beginning;
    std::vector<Bytes> streams; // what is said about them
    std::vector<Packet> packets;
};

RealMedia ReadRealMedia(const std::string& name)
{
    constexpr size_t kHeaderSize = 18;
    constexpr size_t kPacketHeaderSize = 12;
    const Bytes file = ReadFile(MediaPath(name));
    RealMedia film;
    size_t place = 0;
    for (;;)
    {
        const size_t size = ReadNumber(file, place + 4, 4);
        const auto chunk = std::span(file).subspan(place, size);
        if (std::ranges::equal(chunk.first(4), std::string_view("DATA")))
        {
            break;
        }
        const bool isStream = std::ranges::equal(chunk.first(4), std::string_view("MDPR"));
        Bytes& target = isStream ? film.streams.emplace_back() : film.beginning;
        target.insert(target.end(), chunk.begin(), chunk.end());
        place += size;
    }
    const uint32_t count = ReadNumber(file, place + 10, 4);
    place += kHeaderSize;
    for (uint32_t i = 0; i < count; ++i)
    {
        const auto packet = std::span(file).subspan(place, ReadNumber(file, place + 2, 2));
        place += packet.size();
        film.packets.push_back({
            .stream = ReadNumber(packet, 4, 2),
            .time = ReadNumber(packet, 6, 4),
            .isKey = (packet[11] & 2) != 0,
            .data = Bytes(packet.begin() + kPacketHeaderSize, packet.end()),
        });
    }
    return film;
}

// The same film for a slower connection.
Bytes MakeStream(Bytes stream, uint32_t number, uint32_t rate)
{
    stream[10] = static_cast<uint8_t>(number >> 8);
    stream[11] = static_cast<uint8_t>(number);
    WriteNumber(stream.begin() + 12, rate);
    WriteNumber(stream.begin() + 16, rate);
    return stream;
}

// In a chunk that has only one stream, the packets have a longer header. It says by which rule they are chosen: the
// first is for those that need no others.
void AppendPackets(Bytes& file, const std::vector<RealMedia::Packet>& packets, bool isAlone, bool isLast)
{
    Bytes content;
    for (const RealMedia::Packet& packet : packets)
    {
        Append(content, isAlone ? 1 : 0, 2);
        Append(content, packet.data.size() + (isAlone ? 13 : 12), 2);
        Append(content, packet.stream, 2);
        Append(content, packet.time, 4);
        Append(content, isAlone && !packet.isKey ? 1 : 0, isAlone ? 2 : 1);
        Append(content, packet.isKey ? (isAlone ? 3 : 2) : 0, 1);
        content.insert(content.end(), packet.data.begin(), packet.data.end());
    }
    const size_t size = 18 + content.size();
    const size_t next = isLast ? 0 : file.size() + size;
    Append(file, "DATA");
    Append(file, size, 4);
    Append(file, 0, 2);
    Append(file, packets.size(), 4);
    Append(file, next, 4);
    file.insert(file.end(), content.begin(), content.end());
}

// Most of these files were made for several connections. What people have is what came over one of them, but the
// headers still say that there is more.
TEST(RealMediaFile, MayListStreamsThatAreNotThere)
{
    const auto expected = ReadFrames(ReadFile(MediaPath("movie.rm")), L"film.rm");
    ASSERT_EQ(expected.size(), 2u);
    EXPECT_EQ(expected[0].size(), 30u);
    EXPECT_GT(expected[1].size(), 25u);

    const RealMedia film = ReadRealMedia("movie.rm");
    Bytes file = film.beginning;
    for (const uint32_t number : {2, 3})
    {
        for (const Bytes& stream : film.streams)
        {
            const Bytes other = MakeStream(stream, 2 * number + stream[11], 300'000);
            file.insert(file.end(), other.begin(), other.end());
        }
    }
    for (const Bytes& stream : film.streams)
    {
        file.insert(file.end(), stream.begin(), stream.end());
    }
    AppendPackets(file, film.packets, false, true);
    EXPECT_EQ(ReadFrames(file, L"film.rm"), expected);
}

// Others have everything, and each stream in a place of its own.
TEST(RealMediaFile, MayHaveAChunkForEveryStream)
{
    const auto original = Open(ReadFile(MediaPath("movie.rm")), L"film.rm");
    const auto expected = ReadFrames(*original);
    const RealMedia film = ReadRealMedia("movie.rm");
    Bytes file = film.beginning;
    const std::array<Bytes, 4> streams{
        MakeStream(film.streams[0], 2, 20'000),
        film.streams[0],
        film.streams[1],
        MakeStream(film.streams[1], 3, 8'000),
    };
    for (const Bytes& stream : streams)
    {
        file.insert(file.end(), stream.begin(), stream.end());
    }
    constexpr uint32_t kNumbers[] = {2, 0, 1, 3};
    for (const uint32_t number : kNumbers)
    {
        std::vector<RealMedia::Packet> packets;
        for (const RealMedia::Packet& packet : film.packets)
        {
            const bool isSlower = number >= 2;
            const bool isWanted = packet.stream == number % 2 && (!isSlower || packets.size() < 5);
            if (isWanted)
            {
                packets.push_back(packet);
                packets.back().stream = number;
            }
        }
        AppendPackets(file, packets, true, number == 3);
    }

    const auto demuxer = Open(file, L"film.rm");
    EXPECT_EQ(demuxer->Duration(), original->Duration());
    EXPECT_EQ(ReadFrames(*demuxer), expected);

    demuxer->Seek(kSecond / 2);
    const auto rest = ReadFrames(*demuxer);
    ASSERT_EQ(rest.size(), 2u);
    ASSERT_EQ(rest[0].size(), 20u) << "from the key frame on";
    EXPECT_TRUE(rest[0].front().isKey);
    EXPECT_TRUE(std::ranges::equal(rest[0], std::span(expected[0]).last(20)));
    ASSERT_FALSE(rest[1].empty());
    EXPECT_NEAR(static_cast<double>(rest[1].front().time), 0.5 * kSecond, 0.04 * kSecond);
}

} // namespace
} // namespace lctest
