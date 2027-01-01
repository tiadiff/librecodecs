#pragma once

// Reads parts in the format IGES (.igs, .iges), with which programs for construction exchanged them before there was
// STEP. Everything in it has a counterpart there, so it is translated.

#include "image/model_file.h"

namespace lc
{

bool IsIges(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
Model ReadIges(std::span<const uint8_t> file);

} // namespace lc
