#pragma once

// The colours of old video formats whose pixels are only numbers of colours.

#include "common/ffmpeg.h"

namespace lc
{

// 256 colours of the form 0xAARRGGBB. Empty when a stream has no palette, or brings it along itself.
using Palette = std::vector<uint32_t>;

// From the attribute MF_MT_PALETTE, which the AVI source of Windows sets.
Palette ReadAviPalette(std::span<const uint8_t> entries);

struct QuickTimeColors
{
    int depth = 0; // bits per pixel, and 32 more for shades of grey
    Palette palette;
};

// From an entry of the sample description of a QuickTime file.
QuickTimeColors ReadQuickTimeColors(std::span<const uint8_t> sampleEntry, AVCodecID codec);

} // namespace lc
