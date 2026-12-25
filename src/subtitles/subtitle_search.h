#pragma once

// Not every file says which subtitles it has. These functions look for them in a few places, which takes some
// megabytes, so they are only for files that are on the computer or near it. The place in the file stays as it is.

#include "subtitles/subtitle_converter.h"

#include <map>

namespace lc
{

// Many stations have subtitles on a page of teletext, but only announce the first page.
std::vector<SubtitleLanguage> SearchTeletext(const AVFormatContext& context, const AVStream& stream);

// FFmpeg only knows the streams of a DVD that it has come across, and often nobody speaks for minutes. These are the
// identifiers of those with subtitles, and where one begins.
std::map<int, int64_t> SearchDvdSubtitles(const AVFormatContext& context);

} // namespace lc
