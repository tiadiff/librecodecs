#pragma once

// The pieces that the picture of a sensor is stored in. Every one can be read alone.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

struct RawTileFormat
{
    int compression = 0; // the number that TIFF has for it
    int width = 0;
    int height = 0;
    int channels = 1; // for each pixel
    int bits = 16;
    bool isLittleEndian = true;
    std::array<uint8_t, 4> mosaic{}; // the colours of two pixels and those below. Only GoPro wants to know that.

    bool IsKnown() const noexcept;
    // Whether each number has as many bits as the brightest one needs, whatever the file says about them.
    bool DependsOnWhite() const noexcept;
};

// Returns the numbers row by row, with the channels of a pixel next to each other. JPEG XL may keep them only roughly,
// so they do not have to be whole. What is missing in a damaged file is 0. Throws when there is nothing at all.
std::vector<float> ReadRawTile(const RawTileFormat& format, std::span<const uint8_t> data, int threads = 1);

} // namespace lc
