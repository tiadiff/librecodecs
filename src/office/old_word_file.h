#pragma once

// Shows the first page of what somebody has written with Word 97 to 2003 (.doc).

#include "image/picture_reader.h"

namespace lc
{

class StorageFile;

bool IsOldWordFile(const StorageFile& storage) noexcept;
// Throws when it is damaged, or needs a password.
std::unique_ptr<PictureReader> OpenOldWordFile(const StorageFile& storage);

} // namespace lc
