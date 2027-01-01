#pragma once

// Reads models of buildings (.ifc). They are lists of walls, windows, pipes and all else that somebody has planned,
// each with a place and a body, from which others are cut out.

#include "image/model_file.h"

namespace lc
{

bool IsIfc(std::span<const uint8_t> beginning) noexcept;

// Throws when it is damaged, or when there is nothing to see. What nobody can draw is missing.
Model ReadIfc(std::span<const uint8_t> file);

} // namespace lc
