#pragma once

// Shows what people who paint with a computer give to each other: brushes, patterns and colours for Photoshop, GIMP and
// other programs.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

// The name of the file helps with colours that are only numbers.
bool IsBrush(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;
// Up to sixteen of what is in it
std::unique_ptr<PictureReader> OpenBrushes(const std::vector<uint8_t>& file, const wchar_t* name);

// What Procreate stores is in archives. Null if it is something else.
std::unique_ptr<PictureReader> OpenBrushes(const ZipFile& archive);

} // namespace lc
