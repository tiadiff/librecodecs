#pragma once

// Draws what plotters get, which draw with pens or cut out letters: HP-GL (.plt, .hpgl).

#include "image/picture_reader.h"

namespace lc
{

bool IsPlot(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenPlot(std::span<const uint8_t> file);

} // namespace lc
