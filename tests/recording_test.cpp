// Recordings that nobody has finished: how long they are, and where a time is in them.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "source/recording.h"
#include "support/media.h"

#include <gtest/gtest.h>

namespace lctest
{
namespace
{

constexpr int64_t kSecond = 10'000'000;

struct OpenFilm
{
    explicit OpenFilm(std::span<const uint8_t> file, const wchar_t* name)
        : input(lc::InputStream::Create(StreamFromMemory(file).get())), context(lc::OpenContainer(*input, name))
    {
    }
    std::unique_ptr<lc::InputStream> input;
    lc::FormatContextPtr context;
};

void Append(std::vector<uint8_t>& file, std::initializer_list<uint8_t> data)
{
    file.insert(file.end(), data);
}

// A film like that of a browser, with one cluster for every second, and in each a frame at its beginning and one after
// half a second. Between them there is something that nobody needs.
std::vector<uint8_t> MakeRecording(int seconds, uint32_t distance)
{
    const std::vector<uint8_t> original = ReadFile(MediaPath("recording.webm"));
    constexpr std::array<uint8_t, 4> kCluster{0x1f, 0x43, 0xb6, 0x75};
    std::vector<uint8_t> file(original.begin(), std::ranges::search(original, kCluster).begin());
    for (int i = 0; i < seconds; ++i)
    {
        const uint32_t time = 1000 * static_cast<uint32_t>(i);
        file.insert(file.end(), kCluster.begin(), kCluster.end());
        Append(file, {0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}); // as long as it takes
        Append(file, {0xe7, 0x83, static_cast<uint8_t>(time >> 16), static_cast<uint8_t>(time >> 8),
                      static_cast<uint8_t>(time)});
        for (const int later : {0, 500})
        {
            Append(file, {0xa3, 0x85, 0x81, static_cast<uint8_t>(later >> 8), static_cast<uint8_t>(later), 0x80, 0});
        }
        Append(file, {0xec, static_cast<uint8_t>(0x10 | distance >> 24), static_cast<uint8_t>(distance >> 16),
                      static_cast<uint8_t>(distance >> 8), static_cast<uint8_t>(distance)});
        // It could even contain what looks like the beginning of another one.
        const size_t end = file.size() + distance;
        Append(file, {0x1f, 0x43, 0xb6, 0x75, 0x01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x1f, 0x43, 0xb6});
        file.resize(end);
    }
    return file;
}

TEST(ClusterFinder, FindsTheWayInALongRecording)
{
    constexpr int kSeconds = 60;
    const std::vector<uint8_t> file = MakeRecording(kSeconds, 200'000);
    const OpenFilm film(file, L"film.webm");
    const int64_t position = avio_tell(film.context->pb);
    const auto finder = lc::ClusterFinder::Create(*film.context);
    ASSERT_TRUE(finder);
    EXPECT_EQ(finder->End(), 1000 * (kSeconds - 1) + 500);
    for (int64_t time = -500; time < 1000 * kSeconds + 500; time += 250)
    {
        const auto cluster = finder->Find(time);
        EXPECT_EQ(cluster.time, 1000 * std::clamp<int64_t>(time / 1000, 0, kSeconds - 1)) << time;
        ASSERT_LT(cluster.place + 4, static_cast<int64_t>(file.size()));
        EXPECT_EQ(file[static_cast<size_t>(cluster.place)], 0x1f) << time;
    }
    EXPECT_EQ(avio_tell(film.context->pb), position) << "the file has to be as it was";
}

// Here the first picture comes a thousandth before the time of its cluster. Whoever goes to that time would miss it.
TEST(ClusterFinder, KnowsWhenTheFirstFrameIsShown)
{
    const auto path = MediaPath("recording.webm");
    const std::vector<uint8_t> file = ReadFile(path);
    const OpenFilm film(file, path.c_str());
    const auto finder = lc::ClusterFinder::Create(*film.context);
    ASSERT_TRUE(finder);
    EXPECT_EQ(finder->Find(600).time, 500);
}

TEST(ClusterFinder, IsOnlyForFilesWithoutALength)
{
    for (const auto& [name, isExpected] : {std::pair("recording.webm", true), std::pair("movie-av1-opus.webm", false),
                                           std::pair("movie-hevc-eac3.mkv", false), std::pair("recording.mp4", false)})
    {
        const auto path = MediaPath(name);
        const OpenFilm film(ReadFile(path), path.c_str());
        EXPECT_EQ(lc::ClusterFinder::Create(*film.context).has_value(), isExpected) << name;
    }
}

TEST(Recording, HasFragments)
{
    for (const auto& [name, isExpected] : {std::pair("recording.mp4", true), std::pair("locked.mp4", true),
                                           std::pair("hevc-main.mp4", false), std::pair("prores-422hq.mov", false)})
    {
        const auto path = MediaPath(name);
        const std::vector<uint8_t> file = ReadFile(path);
        const OpenFilm film(file, path.c_str());
        EXPECT_EQ(lc::HasFragments(*film.context), isExpected) << name;
    }
}

// The camera was switched off, or the disk was full.
TEST(Recording, EndsWhereItWasInterrupted)
{
    for (const std::string name : {"recording.webm", "recording.mp4"})
    {
        const auto path = MediaPath(name);
        const std::vector<uint8_t> file = ReadFile(path);
        int64_t before = 0;
        for (const double part : {0.4, 1.0})
        {
            const auto size = static_cast<size_t>(part * static_cast<double>(file.size()));
            const auto stream = StreamFromMemory(std::span(file).first(size));
            const lc::Demuxer demuxer(lc::InputStream::Create(stream.get()), path.c_str());
            EXPECT_TRUE(demuxer.CanSeek()) << name;
            EXPECT_GT(demuxer.Duration(), before) << name;
            EXPECT_LT(demuxer.Duration(), kSecond * 11 / 10) << name;
            before = demuxer.Duration();
        }
        EXPECT_GT(before, kSecond * 95 / 100) << name;
    }
}

// What was cut out of a film, or recorded from a station, has the times it had there. Players would wait for them.
TEST(Recording, MayHaveBegunSomeTimeAgo)
{
    for (const auto& [name, seconds] : {std::pair("late.wmv", 1.05), std::pair("late.mkv", 0.2)})
    {
        const auto path = MediaPath(name);
        const std::vector<uint8_t> file = ReadFile(path);
        EXPECT_TRUE(IsTaken(file, path.c_str())) << name;
        lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), path.c_str());
        EXPECT_NEAR(static_cast<double>(demuxer.Duration()) / kSecond, seconds, 0.1) << name;
        demuxer.Select(0, true);
        const auto unit = demuxer.Read();
        ASSERT_TRUE(unit) << name;
        EXPECT_LT(unit->packet->pts, kSecond / 10) << name;
    }
}

// The header of a broadcast over the web was written before anybody knew how long it would take.
TEST(Recording, OfABroadcastHasALength)
{
    std::vector<uint8_t> file = ReadFile(MediaPath("movie.wmv"));
    EXPECT_FALSE(IsTaken(file, L"film.wmv"));
    constexpr std::array<uint8_t, 8> kProperties{0xa1, 0xdc, 0xab, 0x8c, 0x47, 0xa9, 0xcf, 0x11};
    const auto properties = std::ranges::search(file, kProperties).begin();
    ASSERT_GT(file.end() - properties, 100);
    std::fill_n(properties + 56, 3 * 8, uint8_t{0}); // how many packets there are, and how long they take
    EXPECT_TRUE(IsTaken(file, L"film.wmv"));
    properties[88] |= 1; // most programs also write that it was a broadcast
    EXPECT_TRUE(IsTaken(file, L"film.wmv"));

    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.wmv");
    EXPECT_NEAR(static_cast<double>(demuxer.Duration()) / kSecond, 1.05, 0.1);
    ASSERT_TRUE(demuxer.CanSeek());
    demuxer.Select(0, true);
    demuxer.Seek(kSecond * 6 / 10);
    const auto unit = demuxer.Read();
    ASSERT_TRUE(unit);
    EXPECT_TRUE(unit->packet->flags & AV_PKT_FLAG_KEY);
    EXPECT_NEAR(static_cast<double>(unit->packet->pts) / kSecond, 0.33, 0.05) << "a key frame every ten pictures";
}

// AVI files have their index at the end. As long as it is not there, some programs write a number of pictures that is
// far too large, and others none.
TEST(Recording, IsCountedWhenThereIsNoIndex)
{
    const std::vector<uint8_t> original = ReadFile(MediaPath("xvid.avi"));
    const auto place = [&](std::string_view name) {
        const auto found = std::search(original.begin(), original.end(), name.begin(), name.end());
        THROW_HR_IF(E_UNEXPECTED, found == original.end());
        return static_cast<size_t>(found - original.begin());
    };
    constexpr size_t kPictures = 40; // where their number is in the description of the stream
    for (const uint32_t pictures : {uint32_t{0}, uint32_t{1} << 30})
    {
        std::vector<uint8_t> file(original.begin(), original.begin() + static_cast<ptrdiff_t>(place("idx1")));
        memcpy(&file[place("strh") + kPictures], &pictures, sizeof(pictures));
        lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(file).get()), L"film.avi");
        EXPECT_NEAR(static_cast<double>(demuxer.Duration()), kSecond, 0.05 * kSecond) << pictures;
        ASSERT_TRUE(demuxer.CanSeek());
        demuxer.Select(0, true);
        demuxer.Seek(kSecond * 9 / 10);
        const auto unit = demuxer.Read();
        ASSERT_TRUE(unit);
        EXPECT_TRUE(unit->packet->flags & AV_PKT_FLAG_KEY);
        EXPECT_GT(unit->packet->dts, kSecond * 3 / 10) << "there is a key frame every 12 pictures";
    }
}

// A disk that needs more time than anybody wants to wait.
class SlowFile final : public lc::InputStream
{
public:
    explicit SlowFile(std::vector<uint8_t> data) : InputStream(false), m_data(std::move(data))
    {
        Open(static_cast<int64_t>(m_data.size()), true);
    }

private:
    HRESULT ReadBytes(uint8_t* buffer, ULONG size, ULONG* read) noexcept override
    {
        Sleep(5);
        *read = static_cast<ULONG>(std::min<size_t>(size, m_data.size() - m_position));
        memcpy(buffer, m_data.data() + m_position, *read);
        m_position += *read;
        return S_OK;
    }

    HRESULT MoveTo(int64_t position) noexcept override
    {
        m_position = std::min(static_cast<size_t>(position), m_data.size());
        return S_OK;
    }

    std::vector<uint8_t> m_data;
    size_t m_position = 0;
};

// The compressed pictures of a film without everything around them, one or several times.
std::vector<uint8_t> WithoutContainer(const char* name, int times)
{
    const auto path = MediaPath(name);
    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(ReadFile(path)).get()), path.c_str());
    demuxer.Select(0, true);
    std::vector<uint8_t> film;
    while (const auto unit = demuxer.Read())
    {
        film.insert(film.end(), unit->packet->data, unit->packet->data + unit->packet->size);
    }
    std::vector<uint8_t> result;
    for (int i = 0; i < times; ++i)
    {
        result.insert(result.end(), film.begin(), film.end());
    }
    return result;
}

// Nobody waits until a large film has been read from the beginning to the end, only to know how long it is. From the
// part that was read, it is clear how much data there is for every second.
TEST(FilmWithoutContainer, IsNotReadCompletelyIfItIsLarge)
{
    constexpr int kSeconds = 200;
    const std::vector<uint8_t> second = ReadFile(MediaPath("hevc-main.hevc"));
    std::vector<uint8_t> film;
    for (int i = 0; i < kSeconds; ++i)
    {
        film.insert(film.end(), second.begin(), second.end());
    }
    lc::Demuxer demuxer(std::make_unique<SlowFile>(film), L"film.hevc", lc::Demuxer::Purpose::Inspection);
    const double end = static_cast<double>(demuxer.Duration()) / kSecond;
    EXPECT_NEAR(end, kSeconds, 0.05 * kSeconds);
    ASSERT_TRUE(demuxer.CanSeek());
    demuxer.Select(0, true);
    for (const double target : {0.0, 1.7, 100.2, 150.9, kSeconds - 0.1, 0.6})
    {
        SCOPED_TRACE(target);
        demuxer.Seek(static_cast<int64_t>(target * kSecond));
        const auto unit = demuxer.Read();
        ASSERT_TRUE(unit);
        EXPECT_TRUE(unit->packet->flags & AV_PKT_FLAG_KEY);
        const double time = static_cast<double>(unit->packet->dts) / kSecond;
        EXPECT_LE(time, target + 0.05);
        EXPECT_GT(time, std::min(target, end) - 2.0);
        const double place = static_cast<double>(unit->packet->pos) / static_cast<double>(second.size());
        EXPECT_NEAR(place, time, target < 2 ? 0.2 : 0.05 * kSeconds) << "this is where it really is";
        const auto next = demuxer.Read();
        ASSERT_TRUE(next);
        EXPECT_EQ(next->packet->dts, unit->packet->dts + unit->packet->duration);
    }
}

// The first frames say how much data a second needs, but the others may be quieter. Reading everything takes no time.
TEST(SoundWithoutContainer, IsReadToKnowItsLength)
{
    const auto input = lc::InputStream::Create(OpenFile(MediaPath("aac.ts")).get());
    const auto broadcast = lc::OpenContainer(*input, L"aac.ts");
    ASSERT_GE(avformat_find_stream_info(broadcast.get(), nullptr), 0);
    const lc::PacketPtr packet = lc::AllocatePacket();
    std::vector<uint8_t> sound;
    std::vector<uint8_t> last;
    int count = 0;
    for (; av_read_frame(broadcast.get(), packet.get()) >= 0; ++count)
    {
        last.assign(packet->data, packet->data + packet->size);
        sound.insert(sound.end(), last.begin(), last.end());
        av_packet_unref(packet.get());
    }
    constexpr int kQuiet = 200;
    for (int i = 0; i < kQuiet; ++i)
    {
        sound.insert(sound.end(), last.begin(), last.end());
    }
    lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(sound).get()), L"sound.aac");
    EXPECT_NEAR(static_cast<double>(demuxer.Duration()) / kSecond, 1024.0 * (count + kQuiet) / 48000, 0.05);
    demuxer.Select(0, true);
    demuxer.Seek(4 * kSecond);
    const auto unit = demuxer.Read();
    ASSERT_TRUE(unit);
    EXPECT_NEAR(static_cast<double>(unit->packet->pts) / kSecond, 4.0, 0.05);
}

// For that, the file is opened twice. The one who reads MP3 leaves something behind that would be fatal for the next.
TEST(SoundWithoutContainer, MayBeOpenedAgain)
{
    const std::wstring path = MediaPath("movie-flv.flv");
    lc::Demuxer film(lc::InputStream::Create(StreamFromMemory(ReadFile(path)).get()), path.c_str());
    const auto& streams = film.Streams();
    const auto found = std::ranges::find(streams, lc::MediaKind::Audio, &lc::Demuxer::Stream::kind);
    ASSERT_NE(found, streams.end());
    film.Select(static_cast<size_t>(found - streams.begin()), true);
    std::vector<uint8_t> second;
    while (const auto unit = film.Read())
    {
        second.insert(second.end(), unit->packet->data, unit->packet->data + unit->packet->size);
    }
    for (const int seconds : {1, 3, 10, 30})
    {
        std::vector<uint8_t> sound;
        for (int i = 0; i < seconds; ++i)
        {
            sound.insert(sound.end(), second.begin(), second.end());
        }
        for (int i = 0; i < 5; ++i)
        {
            const lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(sound).get()), L"sound.mp3");
            EXPECT_NEAR(static_cast<double>(demuxer.Duration()) / kSecond, seconds, 0.1 * seconds);
        }
    }
}

// FFmpeg takes the numbers of the pictures of Dirac for times. Those of MPEG-4 start over with every film, so whatever
// comes after the first one would never be shown.
TEST(FilmWithoutContainer, HasTimesOfItsOwn)
{
    struct Case
    {
        const char* file;
        const wchar_t* name;
        double seconds;
        int times;
    };
    for (const auto& [file, name, seconds, times] :
         {Case{"dirac.mkv", L"film.drc", 0.13, 1}, Case{"xvid.avi", L"film.m4e", 1.0, 1},
          Case{"xvid.avi", L"film.m4e", 1.0, 2}, Case{"mpeg2.mpg", L"film.m2v", 1.0, 3}})
    {
        SCOPED_TRACE(file);
        const std::vector<uint8_t> film = WithoutContainer(file, times);
        lc::Demuxer demuxer(lc::InputStream::Create(StreamFromMemory(film).get()), name);
        EXPECT_NEAR(static_cast<double>(demuxer.Duration()) / kSecond, seconds * times, 0.07);
        demuxer.Select(0, true);
        const auto listen = [&] {
            std::vector<int64_t> decoded;
            while (const auto unit = demuxer.Read())
            {
                decoded.push_back(unit->packet->dts);
            }
            return decoded;
        };
        const std::vector<int64_t> all = listen();
        ASSERT_GT(all.size(), 3u);
        EXPECT_TRUE(std::ranges::is_sorted(all));
        EXPECT_NEAR(static_cast<double>(all.back()) / kSecond, seconds * times, 0.1);
        demuxer.Seek(demuxer.Duration() * 9 / 10);
        const std::vector<int64_t> rest = listen();
        ASSERT_FALSE(rest.empty());
        EXPECT_TRUE(std::ranges::is_sorted(rest));
        EXPECT_NEAR(static_cast<double>(rest.back()) / kSecond, seconds * times, 0.1);
    }
}

} // namespace
} // namespace lctest
