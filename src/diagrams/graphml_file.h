#pragma once

// Draws graphs in the format GraphML (.graphml), if they come from yEd: only this program also writes down where
// everything is and what it looks like.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsGraphMl(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenGraphMl(const std::vector<uint8_t>& file);

} // namespace lc
