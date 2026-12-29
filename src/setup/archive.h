#pragma once

// Unpacks the archive of a release.

#include <filesystem>

namespace lc
{

// Puts all files of a ZIP archive into a folder. Throws when it is damaged, or when a file would end up elsewhere.
void ExtractArchive(const std::filesystem::path& archive, const std::filesystem::path& folder);

} // namespace lc
