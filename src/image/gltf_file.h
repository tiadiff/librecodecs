#pragma once

// Reads models in the format glTF 2.0 of the Khronos Group, with the pictures on their surfaces. It is made for the
// screen: games, websites and most programs for models know it.

#include "image/model_file.h"

namespace lc
{

bool IsGltf(std::span<const uint8_t> beginning) noexcept;

// Throws when it is damaged. What is in other files is missing.
Model ReadGltf(std::span<const uint8_t> file);

} // namespace lc
