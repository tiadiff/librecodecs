#pragma once

// Shows the beginning of a text on a page, if there is nothing else to see.

#include "image/picture_reader.h"

#include <string>

namespace lc
{

// Null if there are no letters in it.
std::unique_ptr<PictureReader> OpenPlainText(std::wstring_view text);

} // namespace lc
