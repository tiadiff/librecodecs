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

} // namespace lc
