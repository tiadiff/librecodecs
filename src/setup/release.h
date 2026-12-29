#pragma once

// The releases on GitHub: how they are numbered, where they are, and what their files are called. Every installation
// finds its next version with this, so whatever changes here must still work for those that are out there.

#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace lc
{

struct Version
{
    std::array<uint32_t, 3> numbers{};
    bool isStable = false; // a test like 0.15.0-alpha.1 comes before 0.15.0

    auto operator<=>(const Version&) const = default;
};

// Nothing if this is not a version, like 0.15.0 or 0.15.0-alpha.1.
std::optional<Version> ParseVersion(std::wstring_view text);

// Leads to the latest release that is not a test.
inline constexpr wchar_t kLatestRelease[] =
    L"https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS/releases/latest";

struct Release
{
    std::wstring version; // as it is written, like 0.15.0
    std::wstring files;   // the address of its files, up to their names
};

// Reads the address of the page of a release, where the one above ends up. Nothing if it is another page.
std::optional<Release> ReadReleaseAddress(std::wstring_view address);

inline constexpr wchar_t kChecksums[] = L"SHA256SUMS.txt";
std::wstring ArchiveName(std::wstring_view version);

using Checksum = std::array<uint8_t, 32>; // SHA-256

// The checksum of a file in a list that sha256sum could have written.
std::optional<Checksum> FindChecksum(std::string_view list, std::string_view file);

} // namespace lc
