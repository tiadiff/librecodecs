#pragma once

// Finds the icon of an app for phones with Android (.apk). Two tables in formats of their own say which picture it is,
// and there is one for every kind of screen, or a drawing.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

bool HasApp(const ZipFile& archive) noexcept;
// Throws when there is no icon.
std::unique_ptr<PictureReader> OpenAppIcon(const ZipFile& archive);

} // namespace lc
