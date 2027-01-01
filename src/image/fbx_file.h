#pragma once

// Reads models in the format FBX of Autodesk, in which most models for games are sold and exchanged.

#include "image/model_file.h"

namespace lc
{

bool IsFbx(std::span<const uint8_t> beginning) noexcept;

// Throws when it is damaged. Pictures in other files are missing.
Model ReadFbx(std::span<const uint8_t> file);

} // namespace lc
