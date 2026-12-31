#pragma once

// Draws thoughts that somebody has put in order: the maps of FreeMind and Freeplane (.mm), which many schools use, and
// lists in the format OPML, in which programs exchange them.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsMindMap(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenMindMap(const std::vector<uint8_t>& file);

} // namespace lc
