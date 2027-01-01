#pragma once

// Reads models in the format STEP (ISO 10303-21), in which programs for construction exchange parts and machines. There
// are no triangles in it, but surfaces such as planes, cylinders and splines, and the curves at which they end.

#include "image/model_file.h"

namespace lc
{

bool IsStep(std::span<const uint8_t> beginning) noexcept;

// Throws when it is damaged. A face that nobody can draw is missing.
Model ReadStep(std::span<const uint8_t> file);

} // namespace lc
