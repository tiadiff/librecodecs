#pragma once

// Files that were put together in a way with which a source of Windows does not get along, although it knows everything
// that is in them. The place in the file stays as it is.

#include "common/ffmpeg.h"

namespace lc
{

bool IsUnusualMatroska(const AVFormatContext& context);
bool IsUnusualMp4(const AVFormatContext& context);

// These look at more of the file, unless it is slow.
bool IsUnusualAvi(const AVFormatContext& context, bool isSlow);
bool IsUnusualDvd(const AVFormatContext& context, bool isSlow);

bool IsUnusualBroadcast(const AVFormatContext& context);
bool IsUnusualWave(const AVFormatContext& context);

} // namespace lc
