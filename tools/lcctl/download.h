#pragma once

// Gets files from the web. Everything here throws when that does not work, also when the server has no such file.

#include "setup/release.h"

#include <filesystem>

namespace lcctl
{

// Where an address ends up after all redirections.
std::wstring FollowAddress(const std::wstring& address);

// For small files.
std::string DownloadText(const std::wstring& address);

// Returns the checksum of what has arrived.
lc::Checksum DownloadFile(const std::wstring& address, const std::filesystem::path& file);

} // namespace lcctl
