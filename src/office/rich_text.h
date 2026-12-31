#pragma once

// Shows the first page of a text in the Rich Text Format (.rtf), which every program for writing knows.

#include "image/picture_reader.h"

namespace lc
{

bool IsRichText(std::span<const uint8_t> beginning) noexcept;
// Throws when there is nothing in it.
std::unique_ptr<PictureReader> OpenRichText(std::span<const uint8_t> file);

} // namespace lc
