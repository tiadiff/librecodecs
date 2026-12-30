#pragma once

// Finds the first page of a comic. That is an archive with nothing but its pages, and maybe a description.

#include "common/ffmpeg.h"

#include <string>

namespace lc
{

// Which of the files in an archive it is. Throws if this is no comic.
size_t FindFirstPage(const std::vector<std::wstring>& names);

// The page itself, when the archive is of a kind that WinRAR, 7-Zip or tar make. See ZipFile for the others.
std::vector<uint8_t> ReadFirstPage(AVIOContext* file);

} // namespace lc
