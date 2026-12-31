#pragma once

// Shows the first page of a drawing of Visio (.vsdx).

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsDiagram(const ZipFile& archive) noexcept;
// Throws when there is nothing to see.
std::unique_ptr<PictureReader> OpenDiagram(const ZipFile& archive);

} // namespace lc
