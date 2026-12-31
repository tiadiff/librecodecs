#pragma once

// Shows the first slide of a presentation of PowerPoint 97 to 2003 (.ppt).

#include "image/picture_reader.h"

namespace lc
{

class StorageFile;

bool IsOldPresentation(const StorageFile& storage) noexcept;
// Throws when it cannot be read, for example because it has a password.
std::unique_ptr<PictureReader> OpenOldPresentation(const StorageFile& storage);

} // namespace lc
