// Broadcasts and DVDs whose clock starts over: where one recording ends and another one begins, and after 26.5 hours.

#include "pch.h"

#include "common/input_stream.h"
#include "source/demuxer.h"
#include "source/timeline.h"
#include "support/media.h"

#include <gtest/gtest.h>

#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>

namespace lctest
{
namespace
{

constexpr int64_t kSecond = 10'000'000;        // of a presentation
constexpr int64_t kClockSecond = 90'000;       // of the clock in a file
constexpr int64_t kNumbers = int64_t{1} << 33; // it has, and then starts over
constexpr size_t kPacketSize = 188;

// A container without looking at what is inside.
struct OpenedFile
{
    explicit OpenedFile(std::span<const uint8_t> data, const wchar_t* name = L"film.ts")
        : input(lc::InputStream::Create(StreamFromMemory(data).get())), context(lc::OpenContainer(*input, name))
    {
    }

    std::unique_ptr<lc::InputStream> input;
    lc::FormatContextPtr context;
};

// --- Files that only have a clock ----------------------------------------------------------------------------------

struct Recording
{
    int start = 0; // what the clock says at the beginning, in seconds
    int seconds = 0;
    int bytesPerSecond = 500'000;
};

constexpr int kReadingsPerSecond = 25;

// From one time the clock is read to the next.
int64_t PacketsIn(const Recording& recording)
{
    return recording.bytesPerSecond / kReadingsPerSecond / static_cast<int64_t>(kPacketSize);
}

void AddPacket(std::vector<uint8_t>& file, std::optional<int64_t> clock)
{
    const size_t begin = file.size();
    file.resize(begin + kPacketSize, 0xff);
    const auto packet = std::span(file).subspan(begin);
    std::ranges::copy(std::array<uint8_t, 4>{0x47, 0x1f, 0xff, 0x10}, packet.begin()); // filled with nothing
    if (clock)
    {
        const std::array<uint8_t, 12> fields{0x47,
                                             0x01,
                                             0x00,
                                             0x20,
                                             kPacketSize - 5,
                                             0x10,
                                             static_cast<uint8_t>(*clock >> 25),
                                             static_cast<uint8_t>(*clock >> 17),
                                             static_cast<uint8_t>(*clock >> 9),
                                             static_cast<uint8_t>(*clock >> 1),
                                             static_cast<uint8_t>((*clock & 1) << 7 | 0x7e),
                                             0};
        std::ranges::copy(fields, packet.begin());
    }
}

std::vector<uint8_t> MakeFile(const std::vector<Recording>& recordings)
{
    std::vector<uint8_t> file;
    for (const Recording& recording : recordings)
    {
        for (int i = 0; i < recording.seconds * kReadingsPerSecond; ++i)
        {
            AddPacket(file, (recording.start * kClockSecond + i * kClockSecond / kReadingsPerSecond) % kNumbers);
            for (int64_t k = 1; k < PacketsIn(recording); ++k)
            {
                AddPacket(file, std::nullopt);
            }
        }
    }
    return file;
}

int TotalSeconds(const std::vector<Recording>& recordings)
{
    return std::accumulate(recordings.begin(), recordings.end(), 0,
                           [](int sum, const Recording& recording) { return sum + recording.seconds; });
}

TEST(Timeline, FindsEveryRecording)
{
    constexpr int kLast = kNumbers / kClockSecond; // second before the clock starts over
    const std::vector<Recording> cases[] = {
        {{100, 20}, {100, 20}},
        {{100, 4}, {100, 40}},                        // a short one at the beginning
        {{100, 40}, {100, 4}},                        // and at the end
        {{5000, 20}, {10, 20}},                       //
        {{kLast - 20, 60}},                           // the clock starts over in the middle
        {{1, 6}, {1, 7}, {1, 5}, {1, 12}, {1, 10}},   // clips of a camera
        {{100, 30, 200'000}, {100, 10, 2'000'000}},   // of different quality
        {{100, 1}, {100, 1}, {100, 1}},               // all of it is read at once
        {{kLast - 5, 10}, {kLast - 5, 10}, {900, 8}}, // everything together
    };
    for (const std::vector<Recording>& recordings : cases)
    {
        SCOPED_TRACE(::testing::Message() << recordings.size() << " recordings, the first with "
                                          << recordings[0].seconds << " seconds from " << recordings[0].start);
        const std::vector<uint8_t> data = MakeFile(recordings);
        const OpenedFile file(data);
        EXPECT_TRUE(lc::ClockStartsOver(*file.context));
        EXPECT_EQ(avio_tell(file.context->pb), avio_seek(file.context->pb, 0, SEEK_CUR));
        std::optional<lc::Timeline> timeline = lc::Timeline::Create(*file.context);
        ASSERT_TRUE(timeline);
        const int seconds = TotalSeconds(recordings);
        EXPECT_NEAR(static_cast<double>(timeline->Duration()), static_cast<double>(seconds * kSecond), 0.2 * kSecond);

        // Any time leads to the place where the clock says it.
        int64_t place = 0;
        int before = 0;
        for (const Recording& recording : recordings)
        {
            const int64_t second = kReadingsPerSecond * PacketsIn(recording) * static_cast<int64_t>(kPacketSize);
            for (int i = 0; i < recording.seconds; ++i)
            {
                SCOPED_TRACE(::testing::Message() << "second " << before + i);
                const int64_t wanted = (before + i) * kSecond + kSecond / 2;
                const lc::Timeline::Position found = timeline->Find(wanted);
                EXPECT_LE(found.place, place + i * second + second / 2);
                EXPECT_GE(found.place, place + i * second + second * 4 / 10);
                EXPECT_LE(found.time, wanted);
                EXPECT_GE(found.time, wanted - kSecond / 10);

                // What the file says there, together with the shift, is that time.
                const std::vector<lc::ClockReading> run = lc::ClockReader(*file.context).ReadRun(found.place);
                ASSERT_FALSE(run.empty());
                const double shifted =
                    static_cast<double>(run.front().time) / kClockSecond + static_cast<double>(found.shift) / kSecond;
                EXPECT_NEAR(shifted - recordings[0].start, static_cast<double>(found.time) / kSecond, 0.1);
            }
            place += recording.seconds * second;
            before += recording.seconds;
        }
    }
}

// The number of bytes for a second is not always the same, and something may be missing.
TEST(Timeline, IsNotNeededForOrdinaryFiles)
{
    const std::vector<Recording> cases[] = {
        {{100, 40}},
        {{100, 10, 2'000'000}, {110, 60, 100'000}},
        {{100, 60, 100'000}, {160, 10, 2'000'000}, {170, 60, 100'000}},
        {{100, 10, 2'000'000}, {110, 900, 10'000}},
        {{100, 20}, {200, 20}},
        {{0, 2}},
    };
    for (const std::vector<Recording>& recordings : cases)
    {
        const std::vector<uint8_t> data = MakeFile(recordings);
        const OpenedFile file(data);
        EXPECT_FALSE(lc::ClockStartsOver(*file.context)) << TotalSeconds(recordings);
        EXPECT_FALSE(lc::Timeline::Create(*file.context)) << TotalSeconds(recordings);
    }
}

// Windows plays these, but it looks as if hours were missing in between.
TEST(Timeline, LeavesOutWhatNobodyHasRecorded)
{
    for (const std::vector<Recording>& recordings :
         {std::vector<Recording>{{100, 20}, {5000, 20}}, {{100, 3}, {5000, 30}, {90000, 12}}})
    {
        const std::vector<uint8_t> data = MakeFile(recordings);
        const OpenedFile file(data);
        EXPECT_FALSE(lc::ClockStartsOver(*file.context));
        const auto timeline = lc::Timeline::Create(*file.context);
        ASSERT_TRUE(timeline);
        EXPECT_EQ(timeline->Shifts().size(), recordings.size());
        EXPECT_NEAR(static_cast<double>(timeline->Duration()), static_cast<double>(TotalSeconds(recordings) * kSecond),
                    0.2 * kSecond);
    }
}

TEST(Timeline, IgnoresDamage)
{
    uint32_t random = 1;
    for (const int seconds : {6, 30}) // all of the first file is read, but only parts of the second
    {
        std::vector<uint8_t> data = MakeFile({{100, seconds}});
        int clocks = 0;
        for (size_t begin = 0; begin < data.size(); begin += kPacketSize)
        {
            if (data[begin + 1] == 0x01 && ++clocks % 10 == 0)
            {
                random = random * 1664525 + 1013904223;
                data[begin + 6 + random / 256 % 4] = static_cast<uint8_t>(random >> 16);
            }
        }
        ASSERT_EQ(clocks, seconds * kReadingsPerSecond);
        const OpenedFile file(data);
        EXPECT_FALSE(lc::ClockStartsOver(*file.context)) << seconds;
        EXPECT_FALSE(lc::Timeline::Create(*file.context)) << seconds;
    }
}

TEST(Timeline, KnowsTheClocksOfDvds)
{
    for (const char* name : {"mpeg2.mpg", "mpeg1.mpg", "dvd-pcm.mpg"})
    {
        const std::vector<uint8_t> data = ReadFile(MediaPath(name));
        const OpenedFile file(data, L"film.mpg");
        lc::ClockReader reader(*file.context);
        ASSERT_TRUE(reader.IsPossible()) << name;
        const std::vector<lc::ClockReading> readings = reader.Read(0, reader.FileSize());
        ASSERT_GE(readings.size(), 3u) << name;
        EXPECT_EQ(readings.front().place, 0) << name;
        for (size_t i = 1; i < readings.size(); ++i)
        {
            EXPECT_GE(readings[i].time, readings[i - 1].time) << name;
            EXPECT_LT(readings[i].time, readings[i - 1].time + kClockSecond) << name;
        }
        EXPECT_FALSE(lc::ClockStartsOver(*file.context)) << name;
    }
}

// --- Whole recordings ----------------------------------------------------------------------------------------------

// The times of a packet are spread over five bytes, with a bit that is set after each part.
void MoveTime(std::span<uint8_t> field, int64_t ticks)
{
    int64_t time =
        int64_t{field[0] >> 1 & 7} << 30 | field[1] << 22 | (field[2] >> 1) << 15 | field[3] << 7 | field[4] >> 1;
    time = (time + ticks + kNumbers) % kNumbers;
    field[0] = static_cast<uint8_t>((field[0] & 0xf1) | (time >> 30 & 7) << 1);
    field[1] = static_cast<uint8_t>(time >> 22);
    field[2] = static_cast<uint8_t>((time >> 15) << 1 | 1);
    field[3] = static_cast<uint8_t>(time >> 7);
    field[4] = static_cast<uint8_t>(time << 1 | 1);
}

// The same broadcast at another time of the day. Perhaps only some of its streams.
std::vector<uint8_t> MoveClock(std::vector<uint8_t> file, int64_t ticks, const std::vector<int>& streams = {})
{
    const size_t inFront = file[0] == 0x47 ? 0 : 4; // the packets of Blu-ray Discs begin with the time of their arrival
    for (size_t begin = inFront; begin + kPacketSize <= file.size(); begin += inFront + kPacketSize)
    {
        const auto packet = std::span(file).subspan(begin, kPacketSize);
        const int stream = (packet[1] & 0x1f) << 8 | packet[2];
        if (!streams.empty() && std::ranges::find(streams, stream) == streams.end())
        {
            continue;
        }
        size_t content = 4;
        if ((packet[3] & 0x20) != 0)
        {
            content += size_t{1} + packet[4];
            if (packet[4] >= 7 && (packet[5] & 0x10) != 0)
            {
                const int64_t before =
                    int64_t{packet[6]} << 25 | packet[7] << 17 | packet[8] << 9 | packet[9] << 1 | packet[10] >> 7;
                const int64_t time = (before + ticks + kNumbers) % kNumbers;
                packet[6] = static_cast<uint8_t>(time >> 25);
                packet[7] = static_cast<uint8_t>(time >> 17);
                packet[8] = static_cast<uint8_t>(time >> 9);
                packet[9] = static_cast<uint8_t>(time >> 1);
                packet[10] = static_cast<uint8_t>((packet[10] & 0x7f) | (time & 1) << 7);
            }
        }
        const bool isBeginning = (packet[1] & 0x40) != 0 && content + 19 <= kPacketSize;
        if (isBeginning && packet[content] == 0 && packet[content + 1] == 0 && packet[content + 2] == 1)
        {
            const auto header = packet.subspan(content);
            const int times = header[7] >> 6; // none, the first, or both
            if (times >= 2)
            {
                MoveTime(header.subspan(9, 5), ticks);
            }
            if (times == 3)
            {
                MoveTime(header.subspan(14, 5), ticks);
            }
        }
    }
    return file;
}

// One after the other, as "copy /b" does it.
std::vector<uint8_t> Join(const std::vector<std::vector<uint8_t>>& files)
{
    std::vector<uint8_t> result;
    for (const std::vector<uint8_t>& file : files)
    {
        result.insert(result.end(), file.begin(), file.end());
    }
    return result;
}

struct Unit
{
    size_t stream = 0;
    int64_t place = 0;
    int64_t time = 0;
    int64_t decodingTime = 0;
    bool isKeyFrame = false;
};

std::unique_ptr<lc::Demuxer> Open(std::span<const uint8_t> file, const wchar_t* name)
{
    auto demuxer = std::make_unique<lc::Demuxer>(lc::InputStream::Create(StreamFromMemory(file).get()), name);
    for (size_t i = 0; i < demuxer->Streams().size() + demuxer->Subtitles().size(); ++i)
    {
        demuxer->Select(i, true);
    }
    return demuxer;
}

std::optional<Unit> ReadUnit(lc::Demuxer& demuxer)
{
    const auto unit = demuxer.Read();
    if (!unit)
    {
        return std::nullopt;
    }
    const AVPacket& packet = *unit->packet;
    return Unit{unit->stream, packet.pos, packet.pts, packet.dts, (packet.flags & AV_PKT_FLAG_KEY) != 0};
}

std::vector<Unit> ReadUnits(lc::Demuxer& demuxer)
{
    std::vector<Unit> units;
    while (const auto unit = ReadUnit(demuxer))
    {
        units.push_back(*unit);
    }
    return units;
}

// After a jump there has to be the same as when everything is played. The clock of a DVD is not as exact as the times
// of its pictures.
void ExpectSameAfterJump(lc::Demuxer& demuxer, int64_t target, const std::vector<Unit>& all, double tolerance)
{
    SCOPED_TRACE(::testing::Message() << "after a jump to " << target);
    demuxer.Seek(target);
    bool hasPicture = false;
    int fragments = 0; // of what begins before the place where the reading starts
    for (int i = 0; i < 60; ++i)
    {
        const auto unit = ReadUnit(demuxer);
        if (!unit)
        {
            break;
        }
        // Several frames of sound may begin at the same place.
        double difference = std::numeric_limits<double>::infinity();
        for (const Unit& each : all)
        {
            if (each.stream == unit->stream && each.place == unit->place)
            {
                const bool isTimed = each.time != AV_NOPTS_VALUE && unit->time != AV_NOPTS_VALUE;
                difference =
                    std::min(difference, isTimed ? std::abs(static_cast<double>(each.time - unit->time)) : 0.0);
            }
        }
        if (std::isinf(difference))
        {
            ASSERT_LE(++fragments, 2);
            continue;
        }
        ASSERT_LE(difference, tolerance * kSecond) << "stream " << unit->stream << " at " << unit->time;
        if (unit->stream == 0 && !std::exchange(hasPicture, true))
        {
            ASSERT_TRUE(unit->isKeyFrame);
            ASSERT_LE(unit->time, target + kSecond / 10);
            ASSERT_GT(unit->time, target - kSecond * 3 / 2);
        }
    }
    ASSERT_TRUE(hasPicture);
}

TEST(Timeline, LeadsThroughRecordingsPutTogether)
{
    const std::pair<const char*, const wchar_t*> cases[] = {
        {"movie-mpeg2-ac3.ts", L"film.ts"},
        {"hevc-main.ts", L"film.ts"},
        {"subtitles.m2ts", L"film.m2ts"},
        {"mpeg2.mpg", L"film.mpg"},
    };
    for (const auto& [name, file] : cases)
    {
        SCOPED_TRACE(name);
        const std::vector<uint8_t> recording = ReadFile(MediaPath(name));
        const auto single = Open(recording, file);
        const size_t count = ReadUnits(*single).size();
        std::vector<std::vector<uint8_t>> films{Join({recording, recording, recording})};
        if (file != std::wstring_view(L"film.mpg"))
        {
            films.push_back(Join({MoveClock(recording, 3000 * kClockSecond), recording,
                                  MoveClock(recording, 5000 * kClockSecond), MoveClock(recording, kClockSecond)}));
        }
        for (const std::vector<uint8_t>& film : films)
        {
            const auto demuxer = Open(film, file);
            const auto parts = static_cast<double>(film.size() / recording.size());
            EXPECT_NEAR(static_cast<double>(demuxer->Duration()), parts * static_cast<double>(single->Duration()),
                        0.7 * kSecond);
            const std::vector<Unit> all = ReadUnits(*demuxer);
            EXPECT_EQ(static_cast<double>(all.size()), parts * static_cast<double>(count));
            for (int64_t target = 0; target < demuxer->Duration() && !HasFatalFailure(); target += kSecond * 3 / 10)
            {
                ExpectSameAfterJump(*demuxer, target, all, 0.5);
            }
        }
    }
}

struct Subtitle
{
    size_t track = 0;
    double start = 0;
    double end = 0;
};

// All subtitles of a film with several recordings. In each, the last picture is 2.9 seconds after the beginning, and
// the times of the subtitles are counted from there.
std::vector<std::vector<Subtitle>> ReadSubtitles(std::span<const uint8_t> film, bool areWatched)
{
    constexpr size_t kPicturesInRecording = 30;
    constexpr double kLastPicture = 2.9;
    const auto demuxer = Open(film, L"film.ts");
    const size_t frames = demuxer->Streams().size();
    std::vector<size_t> tracks(demuxer->Subtitles().size());
    std::iota(tracks.begin(), tracks.end(), frames);
    demuxer->Watch(areWatched ? tracks : std::vector<size_t>());

    std::vector<double> pictures;
    std::vector<Subtitle> subtitles;
    while (const auto unit = demuxer->Read())
    {
        const double start = static_cast<double>(unit->packet->pts) / kSecond;
        if (unit->stream == 0)
        {
            pictures.push_back(start);
        }
        else if (unit->stream >= frames)
        {
            const double duration = static_cast<double>(unit->packet->duration) / kSecond;
            subtitles.push_back({unit->stream - frames, start, start + duration});
        }
    }
    std::ranges::sort(pictures);
    std::ranges::stable_sort(subtitles, {}, &Subtitle::track);
    std::vector<std::vector<Subtitle>> recordings(pictures.size() / kPicturesInRecording);
    for (size_t i = 0; i < recordings.size(); ++i)
    {
        const double last = pictures[(i + 1) * kPicturesInRecording - 1];
        const double begin = last - kLastPicture;
        for (const Subtitle& each : subtitles)
        {
            if (each.start >= begin && each.start < last)
            {
                recordings[i].push_back({each.track, each.start - begin, each.end - begin});
            }
        }
    }
    return recordings;
}

// Subtitles come from time to time, so their streams cannot know that another recording has begun.
TEST(Timeline, KeepsTheSubtitlesOfEveryRecording)
{
    const std::vector<uint8_t> recording = ReadFile(MediaPath("broadcast.ts"));
    const std::vector<uint8_t> films[] = {
        Join({recording, recording, recording}),
        Join({MoveClock(recording, 3000 * kClockSecond), recording, MoveClock(recording, 5000 * kClockSecond),
              MoveClock(recording, kClockSecond)}),
        Join({recording, MoveClock(recording, 80'000 * kClockSecond), recording}),
    };
    const std::vector<Subtitle> expected = ReadSubtitles(recording, false).at(0);
    ASSERT_EQ(expected.size(), 8u);
    for (const std::vector<uint8_t>& film : films)
    {
        for (const bool areWatched : {false, true})
        {
            const std::vector<std::vector<Subtitle>> recordings = ReadSubtitles(film, areWatched);
            EXPECT_EQ(recordings.size(), film.size() / recording.size());
            for (const std::vector<Subtitle>& subtitles : recordings)
            {
                SCOPED_TRACE(::testing::Message() << "film " << &film - std::begin(films) << ", recording "
                                                  << &subtitles - recordings.data() << (areWatched ? ", watched" : ""));
                ASSERT_EQ(subtitles.size(), expected.size());
                for (size_t i = 0; i < expected.size(); ++i)
                {
                    EXPECT_EQ(subtitles[i].track, expected[i].track);
                    EXPECT_NEAR(subtitles[i].start, expected[i].start, 0.02) << "subtitle " << i;
                    EXPECT_NEAR(subtitles[i].end, expected[i].end, 0.02) << "subtitle " << i;
                }
            }
        }
    }
}

// Where one ends, the next one goes on at once.
TEST(Timeline, HasNoPauseBetweenRecordings)
{
    for (const char* name : {"movie-mpeg2-ac3.ts", "broadcast.ts"})
    {
        const std::vector<uint8_t> recording = ReadFile(MediaPath(name));
        const auto demuxer = Open(Join({MoveClock(recording, 3000 * kClockSecond), recording}), L"film.ts");
        const std::vector<Unit> units = ReadUnits(*demuxer);
        for (size_t stream = 0; stream < demuxer->Streams().size(); ++stream)
        {
            SCOPED_TRACE(::testing::Message() << name << ", stream " << stream);
            std::vector<double> times;
            for (const Unit& unit : units)
            {
                if (unit.stream == stream)
                {
                    times.push_back(static_cast<double>(unit.decodingTime) / kSecond);
                }
            }
            ASSERT_GT(times.size(), 50u);
            for (size_t i = 1; i < times.size(); ++i)
            {
                EXPECT_NEAR(times[i] - times[i - 1], times[1] - times[0], 0.03) << "after " << times[i - 1];
            }
        }
    }
}

// The packets of a stream become empty ones, which belong to nobody.
void Hide(std::span<uint8_t> file, int stream)
{
    for (; file.size() >= kPacketSize; file = file.subspan(kPacketSize))
    {
        if (((file[1] & 0x1f) << 8 | file[2]) == stream)
        {
            file[1] |= 0x1f;
            file[2] = 0xff;
        }
    }
}

// Whatever comes first after the place where somebody has put two recordings together. In the second one, the sound
// begins before the last of the first one.
TEST(Timeline, KeepsTheStreamsTogether)
{
    constexpr int kSound = 0x101;
    const std::vector<uint8_t> first = MoveClock(ReadFile(MediaPath("broadcast.ts")), 100 * kClockSecond);
    const std::vector<uint8_t> second = MoveClock(first, -kClockSecond * 3 / 2, {kSound});
    const auto original = Open(second, L"film.ts");
    const std::vector<Unit> expected = ReadUnits(*original);
    const auto isFrame = [&](const Unit& unit) { return unit.stream < original->Streams().size(); };

    const auto check = [&](const Unit& cut, bool isSoundLate) {
        SCOPED_TRACE(::testing::Message()
                     << "cut at " << cut.place << ", stream " << cut.stream << (isSoundLate ? ", late sound" : ""));
        std::vector<uint8_t> rest(second.begin() + static_cast<ptrdiff_t>(cut.place), second.end());
        if (isSoundLate)
        {
            Hide(std::span(rest).first(100 * kPacketSize), kSound);
        }
        const auto demuxer = Open(Join({first, MoveClock(rest, 80'000 * kClockSecond)}), L"film.ts");
        std::vector<double> frames; // by how many seconds they are moved
        std::vector<double> subtitles;
        for (const Unit& unit : ReadUnits(*demuxer))
        {
            const int64_t place = unit.place - static_cast<int64_t>(first.size()) + cut.place;
            const auto same = std::ranges::find_if(
                expected, [&](const Unit& each) { return each.stream == unit.stream && each.place == place; });
            const bool isFirstPicture = unit.stream == 0 && place == cut.place; // which does not know it yet
            if (place >= cut.place && same != expected.end() && !isFirstPicture)
            {
                (isFrame(unit) ? frames : subtitles).push_back(static_cast<double>(unit.time - same->time) / kSecond);
            }
        }
        const auto count = std::ranges::count_if(
            expected, [&](const Unit& each) { return !isFrame(each) && each.place >= cut.place; });
        EXPECT_GE(subtitles.size() + 1, static_cast<size_t>(count)); // the beginning of one may be cut off
        ASSERT_FALSE(frames.empty());
        std::ranges::sort(frames);
        const double usual = frames[frames.size() / 2];
        EXPECT_NEAR(frames.front(), usual, 0.2);
        EXPECT_NEAR(frames.back(), usual, 0.2);
        for (const double subtitle : subtitles)
        {
            EXPECT_NEAR(subtitle, usual, 2); // one that comes before them only knows what the clock says
        }
    };
    for (const Unit& cut : expected)
    {
        if (cut.place < static_cast<int64_t>(second.size()) * 2 / 3) // otherwise too little would be left
        {
            check(cut, false);
            check(cut, true);
        }
    }
}

// What comes through the network can only be read once. Nobody knows then that the clock will start over, and a
// subtitle that comes before everything else has no time.
TEST(Timeline, GoesOnWithoutLookingAhead)
{
    const std::vector<uint8_t> first = MoveClock(ReadFile(MediaPath("broadcast.ts")), 100 * kClockSecond);
    const std::vector<Unit> all = ReadUnits(*Open(first, L"film.ts"));
    const auto frames = Open(first, L"film.ts")->Streams().size();
    for (const Unit& cut : all)
    {
        if (cut.place > static_cast<int64_t>(first.size()) / 3)
        {
            break;
        }
        SCOPED_TRACE(::testing::Message() << "cut at " << cut.place << ", stream " << cut.stream);
        const std::vector<uint8_t> rest(first.begin() + static_cast<ptrdiff_t>(cut.place), first.end());
        const std::vector<uint8_t> film = Join({first, MoveClock(rest, 80'000 * kClockSecond)});
        const auto stream = ChangeCapabilities(StreamFromMemory(film).get(), 0, MFBYTESTREAM_IS_SEEKABLE);
        lc::Demuxer demuxer(lc::InputStream::Create(stream.get()), L"film.ts");
        ASSERT_EQ(demuxer.Streams().size(), frames);
        std::vector<size_t> tracks;
        for (size_t i = 0; i < frames + demuxer.Subtitles().size(); ++i)
        {
            demuxer.Select(i, true);
            if (i >= frames)
            {
                tracks.push_back(i);
            }
        }
        demuxer.Watch(tracks);
        size_t pictures = 0;
        size_t subtitles = 0;
        for (const Unit& unit : ReadUnits(demuxer))
        {
            pictures += unit.stream == 0;
            subtitles += unit.stream >= frames;
            EXPECT_GT(unit.time, -kSecond / 1000);
            EXPECT_LT(unit.time, 7 * kSecond);
        }
        EXPECT_GE(pictures, 45u);
        EXPECT_GE(subtitles, 8u);
    }
}

// The first thing that is read of a stream may already belong to the next recording.
TEST(Timeline, KnowsWhatComesRightBeforeAnotherRecording)
{
    const std::vector<uint8_t> recording = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const std::vector<uint8_t> first = MoveClock(recording, 3000 * kClockSecond);
    for (size_t missing = 0; missing < 120; missing += 4) // packets
    {
        SCOPED_TRACE(::testing::Message() << "without the last " << missing);
        const std::vector<uint8_t> film =
            Join({{first.begin(), first.end() - static_cast<ptrdiff_t>(missing * kPacketSize)}, recording});
        const auto demuxer = Open(film, L"film.ts");
        const std::vector<Unit> all = ReadUnits(*demuxer);
        for (int64_t target = kSecond / 2; target < kSecond * 6 / 5 && !HasFatalFailure(); target += kSecond / 50)
        {
            ExpectSameAfterJump(*demuxer, target, all, 0.25);
        }
    }
}

// It may do that anywhere, and the sound is not always at the same place in the file as the pictures.
TEST(Timeline, GoesOnAfterADay)
{
    const std::vector<uint8_t> second = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const std::vector<uint8_t> recording =
        Join({second, MoveClock(second, kClockSecond), MoveClock(second, 2 * kClockSecond)});
    const auto original = Open(recording, L"film.ts");
    const std::vector<Unit> expected = ReadUnits(*original);
    ASSERT_GT(expected.size(), 150u);
    const OpenedFile file(recording);
    const int64_t start = lc::ClockReader(*file.context).ReadRun(0).front().time;
    for (int64_t passed = -kClockSecond / 10; passed < 4 * kClockSecond; passed += kClockSecond / 20 + 7)
    {
        SCOPED_TRACE(::testing::Message() << "after " << passed << " ticks");
        const std::vector<uint8_t> moved = MoveClock(recording, kNumbers - start - passed);
        const auto demuxer = Open(moved, L"film.ts");
        EXPECT_NEAR(static_cast<double>(demuxer->Duration()), static_cast<double>(original->Duration()), 10);
        const std::vector<Unit> units = ReadUnits(*demuxer);
        ASSERT_EQ(units.size(), expected.size());
        for (size_t i = 0; i < units.size(); ++i)
        {
            ASSERT_NEAR(static_cast<double>(units[i].time), static_cast<double>(expected[i].time), 10) << "unit " << i;
            ASSERT_NEAR(static_cast<double>(units[i].decodingTime), static_cast<double>(expected[i].decodingTime), 10)
                << "unit " << i;
        }
        for (int64_t target = 0; target < demuxer->Duration() && !HasFatalFailure(); target += kSecond * 4 / 10)
        {
            ExpectSameAfterJump(*demuxer, target, units, 0.001);
        }
    }
}

// What was still in the memory of the receiver when somebody has changed the channel. It must not decide about
// anything.
TEST(Timeline, LeavesOutWhatWasBeforeTheRecording)
{
    const std::vector<uint8_t> recording = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const auto original = Open(recording, L"film.ts");
    const std::vector<Unit> expected = ReadUnits(*original);
    for (const int hours : {1, 20})
    {
        const std::vector<uint8_t> other = MoveClock(recording, hours * 3600 * kClockSecond);
        for (size_t count = 4; count < 200; count += 4) // packets, with more and more of the clock
        {
            SCOPED_TRACE(::testing::Message() << count << " packets from " << hours << " hours later");
            const std::vector<uint8_t> file =
                Join({{other.begin(), other.begin() + static_cast<ptrdiff_t>(count * kPacketSize)}, recording});
            EXPECT_TRUE(lc::ClockStartsOver(*OpenedFile(file).context));
            const auto demuxer = Open(file, L"film.ts");
            EXPECT_NEAR(static_cast<double>(demuxer->Duration()), static_cast<double>(original->Duration()),
                        0.6 * kSecond);
            const std::vector<Unit> units = ReadUnits(*demuxer);
            ASSERT_GE(units.size(), expected.size() - 4);
            EXPECT_NEAR(static_cast<double>(units.front().time), 0.0, 0.1 * kSecond);
            const int64_t difference = units.back().time - expected.back().time;
            EXPECT_NEAR(static_cast<double>(difference), 0.0, 0.7 * kSecond);
            for (size_t i = 1; i < 40; ++i) // the sound still fits to the pictures
            {
                const Unit& unit = units[units.size() - i];
                const Unit& same = expected[expected.size() - i];
                ASSERT_EQ(unit.stream, same.stream);
                ASSERT_NEAR(static_cast<double>(unit.time - same.time), static_cast<double>(difference), 10);
            }
            ExpectSameAfterJump(*demuxer, demuxer->Duration() / 2, units, 0.7);
        }
    }
}

// One or two damaged times at the beginning are hours away. All streams have to go on together nevertheless.
TEST(Demuxer, DoesNotBelieveAWrongTimeAtTheBeginning)
{
    const std::vector<uint8_t> recording = MoveClock(ReadFile(MediaPath("movie-mpeg2-ac3.ts")), kNumbers / 2);
    const std::vector<Unit> expected = ReadUnits(*Open(recording, L"film.ts"));
    for (const uint8_t stream : {uint8_t{0xe0}, uint8_t{0xbd}}) // of the pictures, and of the sound
    {
        for (const int count : {1, 2})
        {
            for (const uint8_t bits : {uint8_t{0x01}, uint8_t{0x0f}}) // the first ones of an earlier and a later time
            {
                SCOPED_TRACE(::testing::Message()
                             << count << " of stream " << int{stream} << " begin with " << int{bits});
                std::vector<uint8_t> file = recording;
                const std::array<uint8_t, 4> beginning{0, 0, 1, stream};
                auto place = file.begin();
                for (int i = 0; i < count; ++i)
                {
                    place = std::search(place + 1, file.end(), beginning.begin(), beginning.end());
                    ASSERT_NE(place, file.end());
                    ASSERT_EQ(place[9] & 0x0f, 0x09);
                    place[9] = static_cast<uint8_t>((place[9] & 0xf0) | bits);
                    if ((place[7] & 0x40) != 0)
                    {
                        place[14] = static_cast<uint8_t>((place[14] & 0xf0) | bits);
                    }
                }
                const std::vector<Unit> units = ReadUnits(*Open(file, L"film.ts"));
                ASSERT_EQ(units.size(), expected.size());
                const int64_t difference = units.back().time - expected.back().time;
                EXPECT_NEAR(static_cast<double>(difference), 0.0, 0.3 * kSecond);
                for (size_t i = 0; i < units.size(); ++i)
                {
                    ASSERT_NEAR(static_cast<double>(units[i].time), static_cast<double>(expected[i].time),
                                0.5 * kSecond)
                        << "unit " << i;
                    if (i >= units.size() / 2)
                    {
                        ASSERT_NEAR(static_cast<double>(units[i].time - expected[i].time),
                                    static_cast<double>(difference), 0.05 * kSecond)
                            << "sound and pictures do not fit together any more";
                    }
                }
            }
        }
    }
}

// When the reception is bad, only one of the two times of a picture may be damaged. Players would wait for hours until
// they show it, and everything after it.
TEST(Demuxer, DoesNotBelieveATimeFarFromTheOther)
{
    const std::vector<uint8_t> recording = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    const std::vector<Unit> expected = ReadUnits(*Open(recording, L"film.ts"));
    constexpr size_t kShown = 9; // where the times are in a packet
    constexpr size_t kDecoded = 14;
    for (const size_t field : {kShown, kDecoded})
    {
        std::vector<uint8_t> file = recording;
        constexpr std::array<uint8_t, 4> kPicture{0, 0, 1, 0xe0};
        int damaged = 0;
        int pictures = 0;
        for (auto place = std::search(file.begin(), file.end(), kPicture.begin(), kPicture.end()); place != file.end();
             place = std::search(place + 1, file.end(), kPicture.begin(), kPicture.end()))
        {
            const bool hasBoth = (place[7] & 0xc0) == 0xc0;
            if (hasBoth && ++pictures % 3 == 0)
            {
                place[static_cast<ptrdiff_t>(field)] ^= 0x02; // more than three hours
                ++damaged;
            }
        }
        ASSERT_GE(damaged, 3);
        const std::vector<Unit> units = ReadUnits(*Open(file, L"film.ts"));
        ASSERT_EQ(units.size(), expected.size());
        int withoutTime = 0;
        for (size_t i = 0; i < units.size(); ++i)
        {
            SCOPED_TRACE(::testing::Message() << "unit " << i << ", damage at " << field);
            withoutTime += units[i].time == AV_NOPTS_VALUE && expected[i].time != AV_NOPTS_VALUE ? 1 : 0;
            if (units[i].time != AV_NOPTS_VALUE)
            {
                EXPECT_EQ(units[i].time, expected[i].time);
            }
        }
        EXPECT_EQ(withoutTime, field == kShown ? damaged : 0);
    }
}

// The source of Windows loses the pictures there, so it does not get such files.
TEST(RescueHandler, TakesRecordingsWhoseClockStartsOver)
{
    const std::vector<uint8_t> broadcast = ReadFile(MediaPath("movie-mpeg2-ac3.ts"));
    EXPECT_FALSE(IsTaken(broadcast, L"film.ts"));
    EXPECT_FALSE(IsTaken(Join({broadcast, MoveClock(broadcast, kClockSecond)}), L"film.ts")) << "it goes on";
    EXPECT_TRUE(IsTaken(Join({broadcast, broadcast}), L"film.ts"));
    EXPECT_TRUE(IsTaken(MoveClock(broadcast, kNumbers - kClockSecond), L"film.ts"));

    const std::vector<uint8_t> dvd = ReadLongDvd("mpeg2.mpg");
    EXPECT_FALSE(IsTaken(dvd, L"film.mpg"));
    EXPECT_TRUE(IsTaken(Join({dvd, dvd}), L"film.mpg"));
}

// Whoever records a whole channel gets several programs in one file. Their clocks have nothing in common.
TEST(Demuxer, PlaysTheFirstProgram)
{
    const std::vector<uint8_t> file = ReadFile(MediaPath("two-programs.ts"));
    std::vector<uint8_t> late; // It takes a while until the table comes that says what the first one consists of.
    for (size_t begin = 0; begin < file.size(); begin += kPacketSize)
    {
        const auto packet = std::span(file).subspan(begin, kPacketSize);
        const bool isTable = (packet[1] & 0x1f) == 0x10 && packet[2] == 0x00;
        if (!isTable || begin > file.size() / 2)
        {
            late.insert(late.end(), packet.begin(), packet.end());
        }
    }
    for (const std::vector<uint8_t>& recording : {file, late})
    {
        for (const auto& [hours, streams] :
             {std::pair(0, std::vector{0x100, 0x101}), std::pair(1, std::vector{0x100, 0x101}),
              std::pair(1, std::vector{0x102, 0x103}), std::pair(20, std::vector{0x102, 0x103})})
        {
            SCOPED_TRACE(::testing::Message() << "stream " << streams[0] << " is " << hours << " hours later");
            const auto demuxer = Open(MoveClock(recording, hours * 3600 * kClockSecond, streams), L"film.ts");
            ASSERT_EQ(demuxer->Streams().size(), 2u);
            UINT32 width = 0;
            UINT32 height = 0;
            EXPECT_HRESULT_SUCCEEDED(
                MFGetAttributeSize(demuxer->Streams()[0].type.get(), MF_MT_FRAME_SIZE, &width, &height));
            EXPECT_EQ(width, 160u);
            EXPECT_NEAR(static_cast<double>(demuxer->Duration()), 1.0 * kSecond, 0.1 * kSecond);
            const std::vector<Unit> units = ReadUnits(*demuxer);
            for (const size_t stream : {0, 1})
            {
                std::vector<Unit> own;
                std::ranges::copy_if(units, std::back_inserter(own),
                                     [&](const Unit& unit) { return unit.stream == stream; });
                ASSERT_GT(own.size(), 20u);
                EXPECT_NEAR(static_cast<double>(own.front().time), 0.0, 0.1 * kSecond) << "stream " << stream;
                EXPECT_NEAR(static_cast<double>(own.back().time), 1.0 * kSecond, 0.15 * kSecond) << "stream " << stream;
            }
            for (int64_t target = 0; target < demuxer->Duration() && !HasFatalFailure(); target += kSecond / 5)
            {
                ExpectSameAfterJump(*demuxer, target, units, 0.001);
            }
        }
    }
}

} // namespace
} // namespace lctest
