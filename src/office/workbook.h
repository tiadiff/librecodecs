#pragma once

// Shows the beginning of a table that somebody has made with Excel (.xlsx), without Excel.

#include "image/picture_reader.h"

#include <string>

namespace lc
{

class ZipFile;

bool IsWorkbook(const ZipFile& archive) noexcept;
// Throws when it is damaged, or there is nothing to see.
std::unique_ptr<PictureReader> OpenWorkbook(const ZipFile& archive);

} // namespace lc
