#pragma once

// Shows the first page of a book or a document that somebody has scanned into a DjVu file. Many libraries and archives
// have such files. Explorer shows that.

#include "common/input_stream.h"
#include "image/picture_reader.h"

namespace lc
{

bool IsDjvu(std::span<const uint8_t> beginning) noexcept;
// Throws when the pages are in other files.
std::unique_ptr<PictureReader> OpenDjvu(AVIOContext* file);

} // namespace lc
