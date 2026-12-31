#pragma once

// Shows the beginning of a table that Excel has stored in the format that opens faster (.xlsb). It is an archive like
// .xlsx, but the cells and their looks are records instead of texts.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsBinaryWorkbook(const ZipFile& archive) noexcept;
// Throws when it is damaged, or there is nothing to see.
std::unique_ptr<PictureReader> OpenBinaryWorkbook(const ZipFile& archive);

} // namespace lc
