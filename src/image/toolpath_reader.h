#pragma once

// Shows what machines make that print, mill, cut or engrave something. What they get is a text that says where to go
// next, and is called G-code.

#include "image/picture_reader.h"

namespace lc
{

// Programs do not agree about how such a file begins, so its name counts as well.
bool IsToolPath(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenToolPath(std::span<const uint8_t> file);

} // namespace lc
