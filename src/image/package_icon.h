#pragma once

// Finds the icons in packages of programs: apps for iPhones (.ipa), those from the shop of Microsoft (.msix, .appx, and
// bundles of them), and what programmers use in their own programs (.nupkg). See app_file.h for those with Android.

#include "image/picture_reader.h"

namespace lc
{

class ZipFile;

// Null if it is something else. Throws when there is no icon.
std::unique_ptr<PictureReader> OpenIconOfPackage(const ZipFile& archive);

} // namespace lc
