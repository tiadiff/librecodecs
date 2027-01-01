#pragma once

// Draws where somebody has been or wants to go: what watches, phones, and programs for maps write down.

#include "image/picture_reader.h"

namespace lc
{

bool IsTrack(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenTrack(std::span<const uint8_t> file);

} // namespace lc
