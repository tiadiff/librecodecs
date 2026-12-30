#pragma once

// Shows the letters of a font for websites (.woff, .woff2). Windows does that itself, but only for other fonts.

#include "image/picture_reader.h"

namespace lc
{

bool IsWebFont(std::span<const uint8_t> beginning) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenWebFont(std::span<const uint8_t> file);

} // namespace lc
