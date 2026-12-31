#pragma once

// Takes apart what was packed as a whole, such as .svgz, .emz and .spz, or was written with letters.

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace lc
{

bool IsPacked(std::span<const uint8_t> file) noexcept;

// Of a damaged file, what comes before the damage. Empty if it is longer than allowed.
std::vector<uint8_t> Unpack(std::span<const uint8_t> file, size_t most);

// The same for data without a beginning that says so, such as those in archives.
std::vector<uint8_t> UnpackBare(std::span<const uint8_t> data, size_t most);

// Only the first bytes, for finding out what it is.
std::vector<uint8_t> UnpackBeginning(std::span<const uint8_t> beginning, size_t count);

// Files in texts are written with 64 letters. Everything else is left out, such as the ends of lines.
std::vector<uint8_t> FromBase64(std::string_view text);

} // namespace lc
