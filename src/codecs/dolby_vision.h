#pragma once

// Dolby Vision in its own colours: profile 5, and profile 10.0 with AV1. To everybody who takes them for ordinary ones,
// the pictures look purple and green. With each one comes a list of instructions that turns it into HDR10. The rest of
// what it says is about adapting the film to a darker screen, and that is left to those who know the screen.

#include "codecs/color.h"

namespace lc
{

// The instructions for a picture. All components are numbers from 0 to 1, of which each step of a 10-bit value is
// 1/1024.
struct DolbyVision
{
    // First, each component gets a new value from a polynomial. That can depend on the other components, too.
    struct Piece
    {
        float begin = 0;
        float constant = 0;
        std::array<std::array<float, 7>, 3> factors{}; // for each power, those of x, y, z, xy, xz, yz and xyz
    };
    struct Curve
    {
        std::vector<Piece> pieces; // up to eight, each of which is valid until the next one begins
        float lowest = 0;          // everything beyond these is replaced by them
        float highest = 1;
        bool isMixed = false; // it depends on more than the component it is for
    };
    std::array<Curve, 3> curves;

    // Then come the signals of three kinds of cones in the eye, with the curve of SMPTE ST 2084.
    std::array<float, 3> offset{};
    std::array<std::array<float, 3>, 3> toCones{};
    // And with the light that belongs to them, that for the primaries of BT.2020.
    std::array<std::array<float, 3>, 3> toRgb{};

    HdrMetadata hdr;
};

constexpr size_t kMaxDolbyVisionPieces = 8;

// Whether the pictures of a stream need instructions, as far as its container knows that.
bool HasDolbyVisionColors(const AVCodecParameters& parameters) noexcept;

// Whether a stream only adds details to another one, as on discs. It is of no use alone.
bool IsSecondDolbyVisionLayer(const AVCodecParameters& parameters) noexcept;

// How the MP4 source of Windows calls these colours in the attribute MF_MT_VIDEO_RENDERER_EXTENSION_PROFILE.
inline constexpr wchar_t kDolbyVisionProfile5[] = L"dvhe.05";

// Nothing when a picture has ordinary colours, or no instructions.
std::optional<DolbyVision> ReadDolbyVision(const AVFrame& frame);

// The value of a curve for three components, which have to be between their lowest and highest values.
float Evaluate(const DolbyVision::Curve& curve, size_t component, const std::array<float, 3>& values) noexcept;

// Where a sample of chroma is, seen from the first of the four pixels it belongs to: 0.5 is halfway to the next one.
struct ChromaSiting
{
    float x = 0;
    float y = 0.5f;
};
ChromaSiting SitingOf(const AVFrame& frame) noexcept;

// The curve of SMPTE ST 2084, in which 1 stands for 10000 nits.
double LightOf(double signal) noexcept;
double SignalOf(double light) noexcept;

} // namespace lc
