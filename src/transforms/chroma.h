#pragma once

// Brings pictures to NV12 and P010, the layouts every player takes: the colours have half the resolution of the
// brightness, and blue and red take turns.

#include "common/ffmpeg.h"

namespace lc
{

// Fills the two planes of the target, which is NV12 or P010, from a picture in 4:2:0 or 4:2:2 with an even size.
// Returns false for everything else, which is a job for swscale.
bool ConvertTo420(const AVFrame& frame, AVPixelFormat target, uint8_t* const planes[], const int strides[]) noexcept;

} // namespace lc
