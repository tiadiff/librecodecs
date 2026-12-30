#pragma once

// Draws files in the format DXF, in which programs for drawings and machines that cut or mill something exchange lines.

#include "image/picture_reader.h"

namespace lc
{

bool IsDxf(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenDxf(std::span<const uint8_t> file);

} // namespace lc
