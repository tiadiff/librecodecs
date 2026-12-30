#pragma once

// Reads models in the format COLLADA (.dae), with which programs for modelling exchange whole scenes.

#include "image/model_file.h"

namespace lc
{

bool IsCollada(std::span<const uint8_t> beginning) noexcept;

// Pictures on the surface are in other files, so they are not there. Throws when there is nothing to see.
Model ReadCollada(std::span<const uint8_t> file);

} // namespace lc
