#pragma once

// Reads models in small formats: 3D Studio (.3ds), OFF, AMF for 3D printers, and those of MagicaVoxel (.vox), which
// consist of cubes.

#include "image/model_file.h"

namespace lc
{

bool IsSimpleModel(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
Model ReadSimpleModel(std::span<const uint8_t> file);

} // namespace lc
