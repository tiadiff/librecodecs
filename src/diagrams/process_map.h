#pragma once

// Draws how work goes on in a company, as somebody has described it in BPMN (.bpmn): what begins it, who does what, and
// where the way divides.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsProcessMap(std::span<const uint8_t> beginning) noexcept;
// Throws when nobody has said where everything is.
std::unique_ptr<PictureReader> OpenProcessMap(const std::vector<uint8_t>& file);

} // namespace lc
