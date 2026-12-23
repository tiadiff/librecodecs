#pragma once

// What it takes to be used by Store apps, which do not look at the registry.

#include "codecs/codec_table.h"

#include <filesystem>

namespace lcctl
{

// Turns the folder of the decoders into an app package that offers them to Store apps. Has to be called
// by someone who may write to the folder.
void CreatePackage(const std::filesystem::path& folder, const std::vector<const lc::Codec*>& codecs);

// Installs the package for the current user; the folder has to stay where it is. Returns the error if there
// was one. ERROR_INSTALL_POLICY_FAILURE means that Windows only accepts signed packages, because its
// developer mode is off.
HRESULT InstallPackage(const std::filesystem::path& folder);
void RemovePackage();
bool IsPackageInstalled();

// The HEIF Image Extensions of Microsoft take every HEIC and AVIF picture before any other decoder is
// asked, and need approved decoders for what is inside. True when they are installed and find none.
bool HeifExtensionBlocksPictures();

} // namespace lcctl
