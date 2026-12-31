#pragma once

// Draws the diagrams of diagrams.net (.drawio, .dio), which was called draw.io before. They are lists of boxes and of
// lines between them, with a style for each. The pictures of its libraries are not in the files.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsGraphModel(std::span<const uint8_t> beginning) noexcept;
// Only the first page on which there is something
std::unique_ptr<PictureReader> OpenGraphModel(const std::vector<uint8_t>& file);

} // namespace lc
