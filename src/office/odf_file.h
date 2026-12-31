#pragma once

// Shows the first page of OpenDocument files: texts (.odt), tables (.ods), presentations (.odp) and drawings (.odg).
// They come from LibreOffice, but many other programs write them as well. OpenOffice.org 1 had almost the same (.sxw,
// .sxc, .sxi and .sxd).

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsOdfFile(const ZipFile& archive) noexcept;
// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenOdfFile(const ZipFile& archive);

// The same as a single text instead of an archive (.fodt, .fods, .fodp and .fodg)
bool IsFlatOdfFile(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenFlatOdfFile(const std::vector<uint8_t>& file);

} // namespace lc
