#pragma once

// What an OpenEXR file says about itself: which of its channels make a picture, and what red, green and blue are.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace lc
{

struct ExrPicture
{
    int part = 0;                                       // a file can consist of several
    std::string layer;                                  // what the names of its channels begin with, may be empty
    std::optional<std::array<float, 8>> chromaticities; // x and y of red, green, blue and white
};

// Renderers store a picture together with what it is made of: every kind of light on its own, distances, masks. This
// finds the finished picture, or what comes closest to it.
ExrPicture FindExrPicture(std::span<const uint8_t> file);

} // namespace lc
