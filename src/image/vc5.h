#pragma once

// GoPro stores what a sensor has seen the way CineForm stores films. The standard for both is called VC-5 (SMPTE
// ST 2073), and has nothing in common with VC-1.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace lc
{

struct Vc5Format
{
    int width = 0;
    int height = 0;
    std::array<uint8_t, 4>
        mosaic{};  // the colours of the first two pixels, and of those below: red is 0, green 1, blue 2
    int bits = 14; // the numbers go as far as these allow
};

// Returns the numbers row by row. Where something is missing in a damaged file, the picture is blurred. Throws when
// there is nothing at all.
std::vector<float> ReadVc5(const Vc5Format& format, std::span<const uint8_t> data, bool useThreads);

} // namespace lc
