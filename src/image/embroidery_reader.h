#pragma once

// Shows what embroidery machines sew. Every maker of such machines has a format of its own, and most of them only say
// where the needle goes.

#include "image/picture_reader.h"

namespace lc
{

// Not all of these files say what they are, so their name counts as well.
bool IsEmbroidery(std::span<const uint8_t> beginning, const wchar_t* name) noexcept;

// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenEmbroidery(std::span<const uint8_t> file, const wchar_t* name);

} // namespace lc
