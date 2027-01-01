#pragma once

// Reads the first picture of files of Aseprite (.aseprite, .ase), with which people draw figures for games out of large
// pixels.

#include "image/picture_reader.h"

namespace lc
{

bool IsSprite(std::span<const uint8_t> beginning) noexcept;

// Throws when it is damaged.
std::unique_ptr<PictureReader> OpenSprite(std::span<const uint8_t> file);

} // namespace lc
