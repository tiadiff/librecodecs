#pragma once

// Takes apart what was packed as a whole, such as .svgz, .emz and .spz.

#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

bool IsPacked(std::span<const uint8_t> file) noexcept;

// Of a damaged file, what comes before the damage. Empty if it is longer than allowed.
std::vector<uint8_t> Unpack(std::span<const uint8_t> file, size_t most);

// Only the first bytes, for finding out what it is.
std::vector<uint8_t> UnpackBeginning(std::span<const uint8_t> beginning, size_t count);

} // namespace lc
