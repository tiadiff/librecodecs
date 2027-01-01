#pragma once

// Shows the beginning of a table that somebody has made with Excel 97 to 2003 (.xls).

#include "image/picture_reader.h"

namespace lc
{

class StorageFile;

bool IsOldWorkbook(const StorageFile& storage) noexcept;
// Throws when it is damaged, or needs a password.
std::unique_ptr<PictureReader> OpenOldWorkbook(const StorageFile& storage);

} // namespace lc
