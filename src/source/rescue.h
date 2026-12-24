#pragma once

// Windows opens MP4, QuickTime and Matroska files itself, and that is best: it knows about subtitles, for example. But
// some have streams inside that it cannot decode, and then most players show nothing of the file at all. This finds out
// whether a file is one of those.

#include "common/input_stream.h"

namespace lc
{

// Reads only the headers.
bool NeedsRescue(InputStream& input, const wchar_t* url);

} // namespace lc
