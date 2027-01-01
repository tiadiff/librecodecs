#pragma once

// When there is little light, every pixel of a sensor sees something else. Cameras remove this grain from their photos,
// and from the numbers of the sensor we have to do it ourselves.

#include "common/ffmpeg.h"

namespace lc
{

// The photo has four bytes for every pixel: blue, green, red and one that is not used. Returns null when there is no
// grain worth mentioning, which is usual. `strongest` becomes how strong it was, in steps of which a screen has 256.
FramePtr ReduceNoise(const AVFrame& photo, float* strongest = nullptr);

} // namespace lc
