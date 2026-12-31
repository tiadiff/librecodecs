#pragma once

// Shows the first page of something that was printed into a file (.xps, .oxps). Windows can draw it.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsPrintedFile(const ZipFile& archive) noexcept;
std::unique_ptr<PictureReader> OpenPrintedFile(std::span<const uint8_t> file);

} // namespace lc
