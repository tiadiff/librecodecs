#pragma once

// What it takes to be used by Store apps, and by components of Windows that are as careful.

#include <filesystem>

namespace lcctl
{

// Sandboxed processes may read the program folder of Windows, but not the folders of a user.
void AllowSandboxedProcesses(const std::filesystem::path& folder);

// Whether Store apps of the current user take our decoders.
bool AreStoreAppsSupported();

// The HEIF Image Extensions of Microsoft take every HEIC and AVIF picture before any other decoder is
// asked, and need approved decoders for what is inside. True when they are installed and find none.
bool HeifExtensionBlocksPictures();

// Version 0.1.0 had an app package for Store apps. It would look for its files when they are gone.
void RemoveOldPackage();

} // namespace lcctl
