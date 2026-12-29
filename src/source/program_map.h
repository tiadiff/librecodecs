#pragma once

// How a broadcast announces its streams. FFmpeg finds out what is in them, whatever the announcement says. Windows only
// looks at those that are announced as something it knows.

#include "common/ffmpeg.h"

#include <map>

namespace lc
{

struct Announcement
{
    uint8_t type = 0;
    bool isDolby = false; // it says so in addition, as in European television, where the type is that of private data
};

// Those of all streams, by their numbers, which FFmpeg calls identifiers. Streams for which there is no table near the
// beginning are left out. The place in the file stays as it is.
std::map<int, Announcement> ReadAnnouncements(const AVFormatContext& context);

// The tables near the beginning may say something else after a moment.
struct TableChanges
{
    // Some receivers begin a recording with tables of their own, and go on with those of the channel. These list other
    // programs, although the streams are the same. Then the source of Windows believes that everything is over.
    bool hasOtherPrograms = false;
    // Where a program that was only sound before gets pictures, because the recording has begun a moment before the
    // film. Otherwise zero.
    int64_t pictures = 0;
};
TableChanges FindTableChanges(const AVFormatContext& context);

// Whoever records a whole channel gets all of its programs in one file, and each has a clock of its own. So only the
// first one is played, preferably one with pictures. Nothing when there is just one, or none that could be played.
const AVProgram* FindProgram(const AVFormatContext& context) noexcept;

// The streams of the program that is played.
std::vector<AVStream*> PlayedStreams(const AVFormatContext& context);

// Where the packets of a broadcast are.
struct PacketLayout
{
    static constexpr size_t kSize = 188; // of each one

    size_t first = 0;
    size_t distance = kSize;
};

// Nothing when this does not look like a part of a broadcast.
std::optional<PacketLayout> FindPackets(std::span<const uint8_t> data) noexcept;

// The number of the stream a packet belongs to.
int StreamOf(std::span<const uint8_t> packet) noexcept;

} // namespace lc
