#pragma once

// What DolbyVisionConverter does in system memory.

#include "codecs/dolby_vision.h"

namespace lc
{

// Turns a picture with 10 bits, in planes or as P010, into one with planes in HDR10. The target has the same size, and
// room for four numbers more in each row. The buffer is only there to be used again for the next picture.
void ConvertDolbyVision(const AVFrame& source, const DolbyVision& instructions, AVFrame& target,
                        std::vector<float>& buffer);

} // namespace lc
