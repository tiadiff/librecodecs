#include "pch.h"

#include "source/timeline.h"
#include "source/program_map.h"

#include <chrono>

namespace lc
{
namespace
{

constexpr int64_t kSecond = 90'000; // of the clock
constexpr AVRational kClockBase{1, 90'000};
constexpr int64_t kNumbers = int64_t{1} << 33; // it has, and then starts over

constexpr int64_t kStep = 128 * 1024;
constexpr int64_t kReadAtOnce = 2 * 1024 * 1024;
constexpr int64_t kLongestSearch = 4 * 1024 * 1024; // for a clock; there should be ten readings in every second
constexpr size_t kCertain = 3;                      // so many readings that fit together cannot be damaged

// Small steps back happen in files that were not made with care, and do no harm.
bool GoesBack(const ClockReading& before, const ClockReading& after) noexcept
{
    return after.time < before.time - kSecond / 2;
}

bool JumpsAhead(const ClockReading& before, const ClockReading& after) noexcept
{
    return after.time > before.time + Timeline::kLongestPause / kTicksPerSecond * kSecond;
}

bool Follows(const ClockReading& before, const ClockReading& after) noexcept
{
    return !GoesBack(before, after) && after.time < before.time + 2 * kSecond;
}

auto KeepPlace(AVIOContext* file)
{
    return wil::scope_exit([file, place = avio_tell(file)] { avio_seek(file, place, SEEK_SET); });
}

// The last thing the clock says in a file.
std::optional<ClockReading> ReadEnd(ClockReader& reader)
{
    const std::vector<ClockReading> readings =
        reader.Read(std::max<int64_t>(0, reader.FileSize() - kReadAtOnce), reader.FileSize());
    for (size_t i = readings.size(); i >= kCertain; --i)
    {
        const auto last = std::span(readings).subspan(i - kCertain, kCertain);
        if (Follows(last[0], last[1]) && Follows(last[1], last[2]))
        {
            return last[2];
        }
    }
    return std::nullopt;
}

// Finds the places where the clock does not go on. Where it says less than further ahead in the file, there is one in
// between. There may also be one where less time has passed than the data in between need, or much more.
class Search
{
public:
    struct Joint
    {
        int64_t place = 0;  // of the first reading after it
        int64_t before = 0; // what the clock would say there if it went on
        int64_t after = 0;  // and what it does say
    };

    // Sometimes it is enough to know that there is one where the clock starts over.
    Search(ClockReader& reader, bool isOneEnough) : m_reader(reader), m_isOneEnough(isOneEnough) {}

    // Returns false when there is no clock.
    bool Run()
    {
        const std::vector<ClockReading> samples = TakeSamples();
        if (samples.empty())
        {
            return false;
        }
        firstReading = samples.front();
        lastReading = samples.back();
        for (size_t i = 1; i < samples.size(); ++i)
        {
            m_intervals.push_back({samples[i - 1], samples[i]});
        }
        if (samples.size() == 2 && lastReading.place - firstReading.place <= 2 * kReadAtOnce)
        {
            Scan(firstReading, lastReading);
            return true;
        }
        // When there are very many, the most important ones have to be enough.
        constexpr int kMostSteps = 50;
        constexpr int kMostStepsIfAny = 200;
        for (int i = 0; i < (joints.empty() ? kMostSteps : kMostStepsIfAny) && !IsTooSlow(); ++i)
        {
            const auto next =
                std::ranges::max_element(m_intervals, {}, [&](const Interval& each) { return StrangeTime(each); });
            if (next == m_intervals.end() || StrangeTime(*next) == 0 || (m_isOneEnough && !joints.empty()))
            {
                break;
            }
            const Interval interval = *next;
            m_intervals.erase(next);
            Explore(interval);
        }
        std::ranges::sort(joints, {}, &Joint::place);
        return true;
    }

    std::vector<Joint> joints; // in the order of the file
    ClockReading firstReading;
    ClockReading lastReading;

private:
    struct Interval
    {
        ClockReading begin;
        ClockReading end;
        double surplusBefore = 0; // when it was a part of a longer one
    };

    // The closer to one of the ends, the more: a short recording there would not be noticed otherwise.
    std::vector<ClockReading> TakeSamples()
    {
        const int64_t size = m_reader.FileSize();
        std::vector<int64_t> places;
        for (int64_t distance = kReadAtOnce; distance < size / 2; distance = distance * 5 / 2)
        {
            places.push_back(distance);
            places.push_back(size - distance);
        }
        places.push_back(0);
        places.push_back(size / 2);
        std::ranges::sort(places);

        std::vector<ClockReading> samples;
        int64_t bytes = 0;
        int64_t time = 0;
        for (const int64_t place : places)
        {
            if (!samples.empty() && (place < samples.back().place + kReadAtOnce || IsTooSlow()))
            {
                continue;
            }
            const std::vector<ClockReading> run = m_reader.ReadRun(place, kSecond / 4);
            if (!run.empty())
            {
                samples.push_back(run.front());
                bytes += run.back().place - run.front().place;
                time += run.back().time - run.front().time;
            }
            else if (samples.empty())
            {
                return samples;
            }
        }
        if (const auto end = ReadEnd(m_reader); end && end->place > samples.back().place)
        {
            samples.push_back(*end);
        }
        m_timePerByte = bytes > 0 ? static_cast<double>(time) / static_cast<double>(bytes) : 0.0;
        return samples;
    }

    // Nobody wants to wait for a network.
    bool IsTooSlow() const { return std::chrono::steady_clock::now() - m_start > std::chrono::milliseconds(500); }

    // How much more time has passed than the data in between need.
    double SurplusOf(const Interval& interval) const noexcept
    {
        const double needed = static_cast<double>(interval.end.place - interval.begin.place) * m_timePerByte;
        return static_cast<double>(interval.end.time - interval.begin.time) - needed;
    }

    // How much time is missing in an interval, or left over. Zero if that means nothing: the data for a second are not
    // always the same, so it has to be a lot. But if there is one place that is looked for, more of them are likely.
    double StrangeTime(const Interval& interval) const noexcept
    {
        const double needed = static_cast<double>(interval.end.place - interval.begin.place) * m_timePerByte;
        const double allowed = joints.empty() ? needed * 2 / 3 + kSecond : std::max(needed / 4, 3.0 * kSecond);
        const double surplus = SurplusOf(interval);
        if (-surplus > allowed || GoesBack(interval.begin, interval.end))
        {
            return -surplus;
        }
        // A quiet night has little data for its time everywhere, but only a jump has all of it in one place.
        const bool isJump = JumpsAhead(interval.begin, interval.end) && surplus > interval.surplusBefore * 3 / 4;
        return isJump && surplus > allowed && !m_isOneEnough ? surplus : 0.0;
    }

    void Explore(const Interval& interval)
    {
        const ClockReading& begin = interval.begin;
        const ClockReading& end = interval.end;
        const int64_t size = end.place - begin.place;
        const bool isCertain = GoesBack(begin, end);
        if (isCertain && m_isOneEnough)
        {
            joints.push_back({end.place, begin.time, end.time});
            return;
        }
        if (size <= kReadAtOnce)
        {
            Scan(begin, end);
            return;
        }
        const std::vector<ClockReading> run = m_reader.ReadRun(begin.place + size / 2);
        if (!run.empty() && run.front().place < end.place)
        {
            const double surplus = std::max(SurplusOf(interval), 0.0);
            m_intervals.push_back({begin, run.front(), surplus});
            m_intervals.push_back({run.front(), end, surplus});
        }
        else if (isCertain)
        {
            joints.push_back({end.place, begin.time, end.time}); // that is as exact as it gets
        }
    }

    // Looks at everything the clock says.
    void Scan(const ClockReading& begin, const ClockReading& end)
    {
        const std::vector<ClockReading> readings = m_reader.Read(begin.place, end.place + kStep);
        ClockReading before = begin;
        int64_t step = 0;
        const auto goOn = [&](const ClockReading& reading) {
            if (GoesBack(before, reading) || (JumpsAhead(before, reading) && !m_isOneEnough))
            {
                joints.push_back({reading.place, before.time + step, reading.time});
            }
            step = Follows(before, reading) ? reading.time - before.time : 0;
            before = reading;
        };
        for (size_t i = 0; i < readings.size() && readings[i].place < end.place; ++i)
        {
            const bool fits = (i > 0 && Follows(readings[i - 1], readings[i])) ||
                              (i + 1 < readings.size() && Follows(readings[i], readings[i + 1]));
            if (fits) // otherwise it is damaged
            {
                goOn(readings[i]);
            }
        }
        goOn(end);
    }

    ClockReader& m_reader;
    const bool m_isOneEnough;
    const std::chrono::steady_clock::time_point m_start = std::chrono::steady_clock::now();
    std::vector<Interval> m_intervals; // that were not looked at yet
    double m_timePerByte = 0;
};

} // namespace

ClockReader::ClockReader(const AVFormatContext& context) : m_file(context.pb), m_size(avio_size(context.pb))
{
    const std::string_view format = context.iformat->name;
    if ((m_file->seekable & AVIO_SEEKABLE_NORMAL) == 0 || m_size <= 0)
    {
        return;
    }
    m_kind = format == "mpegts" ? Kind::Broadcast : format == "mpeg" ? Kind::Dvd : Kind::None;
    const AVProgram* program = FindProgram(context);
    if (!program && context.nb_programs > 0)
    {
        program = context.programs[0];
    }
    constexpr int kNone = 0x1fff;
    if (program && program->pcr_pid > 0 && program->pcr_pid != kNone)
    {
        m_stream = program->pcr_pid;
    }
}

std::vector<ClockReading> ClockReader::Read(int64_t begin, int64_t end)
{
    std::vector<ClockReading> readings;
    std::vector<uint8_t> data(static_cast<size_t>(std::max<int64_t>(0, std::min(end, m_size) - begin)));
    if (data.empty() || avio_seek(m_file, begin, SEEK_SET) < 0)
    {
        return readings;
    }
    const int count = avio_read(m_file, data.data(), static_cast<int>(data.size()));
    data.resize(static_cast<size_t>(std::max(count, 0)));
    if (m_kind == Kind::Broadcast)
    {
        ReadBroadcast(data, begin, readings);
    }
    else if (m_kind == Kind::Dvd)
    {
        ReadDvd(data, begin, readings);
    }
    return readings;
}

std::vector<ClockReading> ClockReader::ReadRun(int64_t place, int64_t duration)
{
    std::vector<ClockReading> run;
    for (int64_t next = place; next < std::min(m_size, place + kLongestSearch); next += kStep)
    {
        for (const ClockReading& reading : Read(next, next + kStep))
        {
            if (!run.empty() && !Follows(run.back(), reading))
            {
                if (run.size() >= kCertain)
                {
                    return run;
                }
                run.clear();
            }
            run.push_back(reading);
            if (run.size() >= kCertain && reading.time - run.front().time >= duration)
            {
                return run;
            }
        }
    }
    return run.size() >= kCertain ? run : std::vector<ClockReading>();
}

// Some of the packets have extra fields, and some of these the clock.
void ClockReader::ReadBroadcast(std::span<const uint8_t> data, int64_t place, std::vector<ClockReading>& readings)
{
    constexpr uint8_t kFirstByte = 0x47;
    size_t distance = 0;
    for (size_t next = 0; next + PacketLayout::kSize <= data.size(); next += distance)
    {
        if (distance == 0 || data[next] != kFirstByte)
        {
            const auto layout = FindPackets(data.subspan(next));
            if (!layout)
            {
                return;
            }
            next += layout->first;
            distance = layout->distance;
        }
        const auto packet = data.subspan(next, PacketLayout::kSize);
        const bool hasClock = (packet[3] & 0x20) != 0 && packet[4] >= 7 && (packet[5] & 0x10) != 0;
        if (hasClock && (!m_stream || *m_stream == StreamOf(packet)))
        {
            m_stream = StreamOf(packet);
            const int64_t time =
                int64_t{packet[6]} << 25 | packet[7] << 17 | packet[8] << 9 | packet[9] << 1 | packet[10] >> 7;
            readings.push_back({place + static_cast<int64_t>(next), time});
        }
    }
}

// Every pack begins with the clock. Some bits in between are always set, and those before tell MPEG-1 from MPEG-2.
void ClockReader::ReadDvd(std::span<const uint8_t> data, int64_t place, std::vector<ClockReading>& readings)
{
    constexpr size_t kHeaderSize = 9;
    for (size_t i = 0; i + kHeaderSize <= data.size(); ++i)
    {
        if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1 || data[i + 3] != 0xba)
        {
            continue;
        }
        const auto clock = data.subspan(i + 4, kHeaderSize - 4);
        if ((clock[0] & 0xc4) == 0x44 && (clock[2] & 4) != 0 && (clock[4] & 4) != 0)
        {
            readings.push_back({place + static_cast<int64_t>(i),
                                int64_t{clock[0] >> 3 & 7} << 30 | (clock[0] & 3) << 28 | clock[1] << 20 |
                                    (clock[2] >> 3) << 15 | (clock[2] & 3) << 13 | clock[3] << 5 | clock[4] >> 3});
        }
        else if ((clock[0] & 0xf1) == 0x21 && (clock[2] & 1) != 0 && (clock[4] & 1) != 0)
        {
            readings.push_back({place + static_cast<int64_t>(i), int64_t{clock[0] >> 1 & 7} << 30 | clock[1] << 22 |
                                                                     (clock[2] >> 1) << 15 | clock[3] << 7 |
                                                                     clock[4] >> 1});
        }
    }
}

bool HasClock(const AVFormatContext& context)
{
    ClockReader reader(context);
    if (!reader.IsPossible())
    {
        return false;
    }
    const auto goBack = KeepPlace(context.pb);
    for (int64_t place = 0; place < std::min(reader.FileSize(), kLongestSearch); place += kStep)
    {
        if (!reader.Read(place, place + kStep).empty())
        {
            return true;
        }
    }
    return false;
}

int64_t FindBeginning(const AVFormatContext& context)
{
    ClockReader reader(context);
    if (!reader.IsPossible())
    {
        return 0;
    }
    const auto goBack = KeepPlace(context.pb);
    const std::vector<ClockReading> run = reader.ReadRun(0, kSecond / 4);
    if (run.empty())
    {
        return 0;
    }
    const ClockReading& beginning = run.front();
    const int64_t needed = (run.back().time - beginning.time) * beginning.place / (run.back().place - beginning.place);
    for (const ClockReading& reading : reader.Read(0, beginning.place + kStep))
    {
        // It has gone on since then if it did not need much more time than the data in between.
        const int64_t step = (beginning.time - reading.time) & (kNumbers - 1);
        if (reading.place < beginning.place && step > 10 * kSecond + 4 * needed && step < kNumbers - kSecond / 2)
        {
            return beginning.place;
        }
    }
    return 0;
}

bool ClockStartsOver(const AVFormatContext& context)
{
    ClockReader reader(context);
    if (!reader.IsPossible())
    {
        return false;
    }
    if (FindBeginning(context) > 0)
    {
        return true;
    }
    const auto goBack = KeepPlace(context.pb);
    Search search(reader, true);
    search.Run();
    return !search.joints.empty();
}

std::optional<Timeline> Timeline::Create(const AVFormatContext& context)
{
    Timeline timeline{ClockReader(context)};
    if (!timeline.m_reader.IsPossible())
    {
        return std::nullopt;
    }
    const auto goBack = KeepPlace(context.pb);
    Search search(timeline.m_reader, false);
    if (!search.Run() || (search.joints.empty() && !FindProgram(context)))
    {
        return std::nullopt;
    }
    Part part{.time = search.firstReading.time};
    timeline.m_parts.push_back(part);
    for (const Search::Joint& joint : search.joints)
    {
        // After all of its bits were used, the clock has just gone on.
        const int64_t step = joint.after + kNumbers - joint.before;
        const int64_t end = part.start + std::max<int64_t>(0, joint.before - part.time);
        part = {joint.place, joint.after, end + (step < kSecond ? step : 0)};
        timeline.m_parts.push_back(part);
    }
    timeline.m_end = part.start + std::max<int64_t>(0, search.lastReading.time - part.time);
    for (const Part& each : timeline.m_parts)
    {
        const int64_t shift = each.start - (each.time - timeline.m_parts.front().time);
        timeline.m_shifts.push_back(av_rescale_q(shift, kClockBase, kTimeBase));
    }
    return timeline;
}

void Timeline::BeginWith(int64_t time) noexcept
{
    const int64_t beginning = av_rescale_q(m_parts.front().time, kClockBase, kTimeBase);
    const auto shift = std::ranges::find_if(m_shifts, [&](int64_t each) {
        const int64_t ahead = time + each - beginning;
        return ahead > -kTicksPerSecond && ahead < 10 * kTicksPerSecond;
    });
    if (shift != m_shifts.end())
    {
        std::ranges::for_each(m_shifts, [first = *shift](int64_t& each) { each -= first; });
    }
}

int64_t Timeline::Duration() const noexcept
{
    return av_rescale_q(m_end, kClockBase, kTimeBase);
}

int64_t Timeline::OnTheClock(int64_t time) noexcept
{
    return av_rescale_q(av_rescale_q(time, kTimeBase, kClockBase) & (kNumbers - 1), kClockBase, kTimeBase);
}

Timeline::Position Timeline::Find(int64_t time)
{
    const int64_t wanted = av_rescale_q(time, kTimeBase, kClockBase);
    const auto next = std::ranges::upper_bound(m_parts.begin() + 1, m_parts.end(), wanted, {}, &Part::start);
    const Part& part = *std::prev(next);
    ClockReading begin{part.place, part.time}; // is not too late
    int64_t end = next != m_parts.end() ? next->place : m_reader.FileSize();
    while (wanted > part.start && end - begin.place > kStep)
    {
        const int64_t middle = begin.place + (end - begin.place) / 2;
        const std::vector<ClockReading> run = m_reader.ReadRun(middle);
        const bool isBefore =
            !run.empty() && run.front().place < end && part.start + run.front().time - part.time <= wanted;
        if (isBefore)
        {
            begin = run.front();
        }
        else
        {
            end = middle;
        }
    }
    if (wanted > part.start)
    {
        for (const ClockReading& reading : m_reader.Read(begin.place, end))
        {
            const bool isBetween = reading.time >= begin.time && part.start + reading.time - part.time <= wanted;
            begin = isBetween ? reading : begin;
        }
    }
    return {
        .place = begin.place,
        .time = av_rescale_q(part.start + begin.time - part.time, kClockBase, kTimeBase),
        .shift = m_shifts[static_cast<size_t>(&part - m_parts.data())],
    };
}

} // namespace lc
