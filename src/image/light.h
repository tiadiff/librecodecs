#pragma once

// Pictures that store light instead of colours for a screen, as renderers and cameras for films do: OpenEXR, Radiance
// HDR, scans of negatives. A lamp in them can be a hundred times as bright as paper.

#include "image/picture.h"

namespace lc
{

// Turns linear red, green and blue into others, row by row.
using ColorMatrix = std::array<float, 9>;

// To the primaries of ordinary screens from others: x and y of red, green, blue and white. Nothing when these make no
// sense.
std::optional<ColorMatrix> MatrixFromPrimaries(std::span<const float, 8> chromaticities) noexcept;

struct LightOptions
{
    bool isPremultiplied = false; // the light is stored multiplied by the opacity
    bool isNegative = false;      // the numbers say how dense a negative is, and not how bright the scene was
    std::optional<ColorMatrix> matrix;
    AVRational pixelAspect{1, 1};
    int maxSize = 0; // shrink the longer side to this length; 0 keeps the size
};

// The numbers that a screen expects for light between 0 and 1, for this many steps.
inline constexpr size_t kScreenSteps = 1 << 16;
const std::vector<uint8_t>& ScreenNumbers();

// What is not brighter than paper looks as it is meant to. The rest is compressed as far as necessary, the way film
// does it. The exposure is only corrected when there would be nothing to see.
Picture RenderLight(const AVFrame& frame, const LightOptions& options);

} // namespace lc
