#pragma once

// Draws what plotters get, which draw with pens or cut out letters: HP-GL (.plt, .hpgl). And what the controllers of
// Ruida get, which are in many machines that cut with a laser (.rd).

#include "image/picture_reader.h"

namespace lc
{

bool IsPlot(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenPlot(std::span<const uint8_t> file);

bool IsLaserJob(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenLaserJob(std::span<const uint8_t> file);

} // namespace lc
