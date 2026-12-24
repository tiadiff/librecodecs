#pragma once

// Broadcasts and DVDs contain a clock, to which the times of their pictures and sounds refer. It starts over after 26.5
// hours, because it only has 33 bits. And where another recording begins in the same file, it says anything. When that
// is less than before, Windows loses the pictures from there on. FFmpeg goes on, but does not know how long such a file
// is, nor where to find a time in it.

#include "common/ffmpeg.h"

namespace lc
{

// What the clock says at a place in the file, in units of 1/90000 s.
struct ClockReading
{
    int64_t place = 0;
    int64_t time = 0;
};

class ClockReader
{
public:
    // Broadcasts may have several clocks, one for each program. This reads the one of the program that is played.
    explicit ClockReader(const AVFormatContext& context);

    bool IsPossible() const noexcept { return m_kind != Kind::None; }
    int64_t FileSize() const noexcept { return m_size; }

    // Everything the clock says between two places.
    std::vector<ClockReading> Read(int64_t begin, int64_t end);

    // The first readings from a place on that belong together, because a single one may be damaged. They last for some
    // time, if the clock does not start over before. Empty when there are none near this place.
    std::vector<ClockReading> ReadRun(int64_t place, int64_t duration = 0);

private:
    enum class Kind
    {
        None,
        Broadcast,
        Dvd,
    };

    void ReadBroadcast(std::span<const uint8_t> data, int64_t place, std::vector<ClockReading>& readings);
    static void ReadDvd(std::span<const uint8_t> data, int64_t place, std::vector<ClockReading>& readings);

    AVIOContext* m_file;
    Kind m_kind = Kind::None;
    int64_t m_size = 0;
    std::optional<int> m_stream; // that has the clock of a broadcast
};

// Whether there is one at all, as far as that can be seen near the beginning. Some receivers leave it out when it is not
// together with the pictures.
bool HasClock(const AVFormatContext& context);

// Some receivers begin a recording with a few packets that they still had from something else. This is where it really
// begins, mostly at zero.
int64_t FindBeginning(const AVFormatContext& context);

// Whether the clock starts over anywhere in the file. It is read in ten to twenty places, and more if they do not fit
// together. The position in the file stays as it is.
bool ClockStartsOver(const AVFormatContext& context);

// The way through a file in which it does, or jumps ahead by minutes. All times are in units of 100 ns.
class Timeline
{
public:
    // Nothing when the clock just goes on. Then FFmpeg finds the way alone, unless there are several clocks.
    static std::optional<Timeline> Create(const AVFormatContext& context);

    int64_t Duration() const noexcept;

    struct Position
    {
        int64_t place = 0; // in the file
        int64_t time = 0;  // what is there, counted from the beginning
        int64_t shift = 0; // what has to be added to the times there, so that they go on from those at the beginning
    };
    // Where to start reading for a time.
    Position Find(int64_t time);

    // What has to be added to the times in each of the parts.
    const std::vector<int64_t>& Shifts() const noexcept { return m_shifts; }

    // The first time that is shown, as the file says it. It may already belong to the second part, because these times
    // are ahead of the clock. Then nothing has to be added in that one.
    void BeginWith(int64_t time) noexcept;

    // After this time, all bits of the clock were used.
    static constexpr int64_t kTurn = ((int64_t{1} << 33) * kTicksPerSecond + 45'000) / 90'000;

    // When the clock jumps ahead by more, nobody has waited for that long, but something has been cut out, or another
    // recording begins.
    static constexpr int64_t kLongestPause = 300 * kTicksPerSecond;

    // Where FFmpeg believes that this has happened, it goes on with larger numbers than those in the file, or begins
    // with negative ones. This gives the number in the file.
    static int64_t OnTheClock(int64_t time) noexcept;

private:
    // From one jump of the clock to the next. The first one begins with the file.
    struct Part
    {
        int64_t place = 0;
        int64_t time = 0;  // what the clock says at the beginning
        int64_t start = 0; // and what it would say if it had started with zero, and never again
    };

    explicit Timeline(const ClockReader& reader) : m_reader(reader) {}

    ClockReader m_reader;
    std::vector<Part> m_parts;
    std::vector<int64_t> m_shifts;
    int64_t m_end = 0;
};

} // namespace lc
