#pragma once

// Draws what machines get that make circuit boards: one layer of a board in the format of Gerber (.gbr, .gtl and many
// others), and the holes in the format of Excellon (.drl).

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsGerber(std::span<const uint8_t> beginning) noexcept;
// The name of the file can say which layer it is, so that it gets the right colour.
std::unique_ptr<PictureReader> OpenGerber(const std::vector<uint8_t>& file, const wchar_t* name);

bool IsDrillFile(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenDrillFile(const std::vector<uint8_t>& file);

} // namespace lc
