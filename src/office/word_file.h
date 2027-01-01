#pragma once

// Shows the first page of what somebody has written with Word (.docx), without Word.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsWordFile(const ZipFile& archive) noexcept;
// Throws when it is damaged.
std::unique_ptr<PictureReader> OpenWordFile(const ZipFile& archive);

} // namespace lc
