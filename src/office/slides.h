#pragma once

// Shows the first slide of a presentation of PowerPoint (.pptx), without PowerPoint.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool IsPresentation(const ZipFile& archive) noexcept;
// Throws when it is damaged.
std::unique_ptr<PictureReader> OpenPresentation(const ZipFile& archive);

} // namespace lc
