#pragma once

// Netpbm pictures that are written as text. That is what the first program of many a student makes that calculates a
// picture, and it is not always right: numbers are too large, negative or missing.

#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

bool IsPortableText(std::span<const uint8_t> file) noexcept;

// The same picture with bytes instead of text, which every decoder knows. Wrong numbers become the closest right one.
std::vector<uint8_t> PackPortableText(std::span<const uint8_t> file);

} // namespace lc
