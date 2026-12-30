#pragma once

// Reads models that were made for the web: VRML (.wrl), and X3D, which came after it and has two ways to be written.

#include "image/model_file.h"

namespace lc
{

bool IsVrml(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
Model ReadVrml(std::span<const uint8_t> file);

} // namespace lc
