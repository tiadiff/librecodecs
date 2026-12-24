#pragma once

// Windows opens MP4, QuickTime, Matroska and AVI files and broadcasts itself, and that is best: nobody knows better
// what its players expect. But some have streams inside that it cannot decode, and then most players show nothing of
// the file at all, or are silent. In others it does not see the subtitles. This finds out whether a file is one of
// those.

#include "common/input_stream.h"

namespace lc
{

// Reads the headers, and the beginning of a stream only when they are not enough.
bool NeedsRescue(InputStream& input, const wchar_t* url);

} // namespace lc
