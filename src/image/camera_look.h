#pragma once

// What a program makes of the numbers of a sensor never looks like the photo that the camera has made of them: every
// maker has his own idea of colours and contrast, and cameras correct what their lenses do wrong. But nearly every raw
// file also contains a small version of the finished photo. Comparing both tells what the camera has done, without
// knowing anything about it.

#include "common/ffmpeg.h"
#include "image/color_matrix.h"

#include <array>
#include <span>
#include <vector>

namespace lc
{

// Red, green and blue for every pixel, in proportion to the light. White is 1, but a sensor may have seen more than
// that of some colours.
struct LightPicture
{
    int width = 0;
    int height = 0;
    std::vector<float> values;
};

struct CameraLook
{
    // What the colours of the sensor have to be multiplied by for white to be white, besides what the file says.
    std::array<float, 3> balance = {1, 1, 1};
    // How bright everything becomes, for light from 0 to 1 in even steps.
    std::vector<float> curve;
    // From the colours that come out of this to those the maker likes, all of them linear and ordinary ones.
    Matrix colors = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    // Where a place of the photo was on the sensor: its distance from the middle, which is 1 in the corners, has to be
    // multiplied by lens[0] + lens[1] * d^2 + lens[2] * d^4.
    std::array<double, 3> lens = {1, 0, 0};
    // The corners get less light than the middle. At a distance on the sensor, it has to be multiplied by e to the
    // power of shading[0] * d^2 + shading[1] * d^4.
    std::array<double, 2> shading = {0, 0};

    // How much both have in common after all that, up to 1, and how far they are apart on average, for a screen on
    // which white is 1.
    double likeness = 0;
    double difference = 1;

    bool ChangesShape() const noexcept;
    double ScaleAt(double distance) const noexcept;
    double GainAt(double distance) const noexcept;
    // Whether this is the same photo at all.
    bool IsConvincing() const noexcept;
};

struct SensorColors
{
    Matrix toWide{};                            // from those of the sensor to the wide ones in which the curve works
    std::array<float, 3> brightest = {1, 1, 1}; // what the sensor can see of each of them, compared with white
    bool isBalanced = false;                    // or nobody knows what was white
};

// Both pictures have to be upright. One may have been cut, or have black bars, which does not matter.
CameraLook FindLook(const LightPicture& sensor, const SensorColors& colors, const LightPicture& finished);

// Moves everything to where the camera had it. The photo has four bytes for every pixel, the last of which is not used.
FramePtr Straighten(const AVFrame& photo, const CameraLook& look);

// The curve works on the darkest and on the brightest colour. The third one stays in proportion, so that the hue does
// not change.
void ApplyCurve(std::span<const float> curve, std::array<float, 3>& color) noexcept;

// The colours in which it does, with the white of D50.
inline constexpr std::array<double, 8> kWideColors = {0.7347, 0.2653, 0.1596, 0.8404, 0.0366, 0.0001, 0.3457, 0.3585};
// From these to ordinary ones.
Matrix WideToScreen() noexcept;

} // namespace lc
