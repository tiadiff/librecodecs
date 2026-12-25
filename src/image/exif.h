#pragma once

// Exif metadata: when and with what a photo was taken.

#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

// The data from the TIFF header on, wherever that is; empty if there is none. It does not ask to turn the picture any
// more, because our readers have already done that.
std::vector<uint8_t> CleanExif(std::vector<uint8_t> data);

} // namespace lc
