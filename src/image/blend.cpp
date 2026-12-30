#include "pch.h"

#include "image/blend.h"

#include <cmath>

namespace lc
{
namespace
{

// The numbers of GIMP. Each of the first ones is an older way to do the same as a later one.
enum Mode : int
{
    kLastOldMode = 22,
    kOverlay = 23,
    kHueOfTone = 24,
    kChromaOfTone = 25,
    kColorOfTone = 26,
    kLightnessOfTone = 27,
    kNormal = 28,
    kBehind = 29,
    kMultiply = 30,
    kScreen = 31,
    kDifference = 32,
    kAddition = 33,
    kSubtract = 34,
    kDarken = 35,
    kLighten = 36,
    kHue = 37,
    kSaturation = 38,
    kColor = 39,
    kValue = 40,
    kDivide = 41,
    kDodge = 42,
    kBurn = 43,
    kHardLight = 44,
    kSoftLight = 45,
    kGrainExtract = 46,
    kGrainMerge = 47,
    kVividLight = 48,
    kPinLight = 49,
    kLinearLight = 50,
    kHardMix = 51,
    kExclusion = 52,
    kLinearBurn = 53,
    kDarkenByLight = 54,
    kLightenByLight = 55,
    kLuminance = 56,
    kEraseColor = 57,
    kErase = 58,
};

constexpr std::array<int, kLastOldMode + 1> kNewModes = {
    kNormal,   kNormal, kBehind,    kMultiply,  kScreen,       kSoftLight,  kDifference, kAddition,
    kSubtract, kDarken, kLighten,   kHue,       kSaturation,   kColor,      kValue,      kDivide,
    kDodge,    kBurn,   kHardLight, kSoftLight, kGrainExtract, kGrainMerge, kEraseColor,
};

using Triple = std::array<float, 3>;

Triple ToTriple(const BlendPixel& pixel) noexcept
{
    return {pixel.red, pixel.green, pixel.blue};
}

template <typename Work>
Triple ForEach(const Triple& first, const Triple& second, Work work) noexcept
{
    return {work(first[0], second[0]), work(first[1], second[1]), work(first[2], second[2])};
}

float LuminanceOf(const Triple& light) noexcept
{
    return 0.2126f * light[0] + 0.7152f * light[1] + 0.0722f * light[2];
}

// --- Lab -----------------------------------------------------------------------------------------------------------

Triple LightToLab(const Triple& light) noexcept
{
    const auto root = [](float value) {
        constexpr float kLinearBelow = 216.0f / 24389;
        return value > kLinearBelow ? std::cbrt(value) : (24389.0f / 27 * value + 16) / 116;
    };
    const float x = root((0.4124564f * light[0] + 0.3575761f * light[1] + 0.1804375f * light[2]) / 0.95047f);
    const float y = root(LuminanceOf(light));
    const float z = root((0.0193339f * light[0] + 0.1191920f * light[1] + 0.9503041f * light[2]) / 1.08883f);
    return {116 * y - 16, 500 * (x - y), 200 * (y - z)};
}

Triple LabToLight(const Triple& lab) noexcept
{
    const auto cube = [](float value) {
        constexpr float kLinearBelow = 6.0f / 29;
        return value > kLinearBelow ? value * value * value : (116 * value - 16) * 27 / 24389;
    };
    const float middle = (lab[0] + 16) / 116;
    const float x = 0.95047f * cube(middle + lab[1] / 500);
    const float y = cube(middle);
    const float z = 1.08883f * cube(middle - lab[2] / 200);
    return {3.2404542f * x - 1.5371385f * y - 0.4985314f * z, -0.9692660f * x + 1.8760108f * y + 0.0415560f * z,
            0.0556434f * x - 0.2040259f * y + 1.0572252f * z};
}

Triple ToSpace(const Triple& color, BlendRule::Space space) noexcept
{
    if (space == BlendRule::Space::Screen)
    {
        return color;
    }
    const Triple light = {ToLight(color[0]), ToLight(color[1]), ToLight(color[2])};
    return space == BlendRule::Space::Lab ? LightToLab(light) : light;
}

Triple FromSpace(const Triple& color, BlendRule::Space space) noexcept
{
    if (space == BlendRule::Space::Screen)
    {
        return color;
    }
    const Triple light = space == BlendRule::Space::Lab ? LabToLight(color) : color;
    return {ToScreen(light[0]), ToScreen(light[1]), ToScreen(light[2])};
}

// --- Hue, saturation and brightness --------------------------------------------------------------------------------

// A colour with the same hue as another one, but with a new highest and a new lowest number.
Triple Stretch(const Triple& hue, float lowest, float highest) noexcept
{
    const auto [low, high] = std::ranges::minmax(hue);
    if (high <= low)
    {
        return {highest, highest, highest};
    }
    const float factor = (highest - lowest) / (high - low);
    return {lowest + (hue[0] - low) * factor, lowest + (hue[1] - low) * factor, lowest + (hue[2] - low) * factor};
}

Triple MixByHue(int mode, const Triple& below, const Triple& above) noexcept
{
    const auto [low, high] = std::ranges::minmax(below);
    const auto [lowAbove, highAbove] = std::ranges::minmax(above);
    switch (mode)
    {
    case kHue:
        return highAbove <= lowAbove ? below : Stretch(above, low, high);
    case kSaturation:
    {
        const float saturation = highAbove > 0 ? (highAbove - lowAbove) / highAbove : 0;
        return high <= low ? below : Stretch(below, high * (1 - saturation), high);
    }
    case kValue:
    {
        const float factor = high > 0 ? highAbove / high : 0;
        return high > 0 ? Triple{below[0] * factor, below[1] * factor, below[2] * factor}
                        : Triple{highAbove, highAbove, highAbove};
    }
    default:
    {
        // The hue and the saturation of one, and the lightness of the other, which is the mean of its limits.
        const float lightness = (low + high) / 2;
        const float lightnessAbove = (lowAbove + highAbove) / 2;
        const float room = 1 - std::abs(2 * lightnessAbove - 1);
        const float saturation = room > 0 ? (highAbove - lowAbove) / room : 0;
        const float half = saturation * (1 - std::abs(2 * lightness - 1)) / 2;
        return Stretch(above, lightness - half, lightness + half);
    }
    }
}

// The same with numbers that come closer to what people see.
Triple MixByTone(int mode, const Triple& below, const Triple& above) noexcept
{
    const float chroma = std::hypot(below[1], below[2]);
    const float chromaAbove = std::hypot(above[1], above[2]);
    switch (mode)
    {
    case kHueOfTone:
    {
        const float factor = chromaAbove > 0 ? chroma / chromaAbove : 0;
        return {below[0], above[1] * factor, above[2] * factor};
    }
    case kChromaOfTone:
    {
        const float factor = chroma > 0 ? chromaAbove / chroma : 0;
        return {below[0], below[1] * factor, below[2] * factor};
    }
    case kColorOfTone:
        return {below[0], above[1], above[2]};
    default:
        return {above[0], below[1], below[2]};
    }
}

// --- One number for each colour ------------------------------------------------------------------------------------

float Divide(float number, float divisor) noexcept
{
    constexpr float kSmallest = 1.0f / 65536;
    return std::abs(divisor) < kSmallest ? (number <= 0 ? 0.0f : 1.0f) : number / divisor;
}

float Dodge(float below, float above) noexcept
{
    return below <= 0 ? 0.0f : std::min(Divide(below, 1 - above), 1.0f);
}

float Burn(float below, float above) noexcept
{
    return below >= 1 ? 1.0f : std::max(1 - Divide(1 - below, above), 0.0f);
}

float Mix(int mode, float below, float above) noexcept
{
    const auto screen = [](float first, float second) { return 1 - (1 - first) * (1 - second); };
    switch (mode)
    {
    case kMultiply:
        return below * above;
    case kScreen:
        return screen(below, above);
    case kOverlay:
        return below > 0.5f ? 1 - 2 * (1 - below) * (1 - above) : 2 * below * above;
    case kDifference:
        return std::abs(below - above);
    case kAddition:
        return below + above;
    case kSubtract:
        return below - above;
    case kDarken:
        return std::min(below, above);
    case kLighten:
        return std::max(below, above);
    case kDivide:
        return Divide(below, above);
    case kDodge:
        return Dodge(below, above);
    case kBurn:
        return Burn(below, above);
    case kHardLight:
        return above > 0.5f ? 1 - (1 - below) * (1 - 2 * (above - 0.5f)) : 2 * below * above;
    case kSoftLight:
        return (1 - below) * below * above + below * screen(below, above);
    case kGrainExtract:
        return below - above + 0.5f;
    case kGrainMerge:
        return below + above - 0.5f;
    case kVividLight:
        return above <= 0.5f ? Burn(below, 2 * above) : Dodge(below, 2 * (above - 0.5f));
    case kPinLight:
        return above > 0.5f ? std::max(below, 2 * (above - 0.5f)) : std::min(below, 2 * above);
    case kLinearLight:
        return below + 2 * above - 1;
    case kHardMix:
        return below + above < 1 ? 0.0f : 1.0f;
    case kExclusion:
        return 0.5f - 2 * (below - 0.5f) * (above - 0.5f);
    case kLinearBurn:
        return below + above - 1;
    default:
        return above;
    }
}

Triple MixAll(const BlendRule& rule, const Triple& below, const Triple& above) noexcept
{
    const int mode = rule.mode;
    if (mode >= kHueOfTone && mode <= kLightnessOfTone)
    {
        return MixByTone(mode, below, above);
    }
    if (mode >= kHue && mode <= kValue)
    {
        return MixByHue(mode, below, above);
    }
    if (mode == kDarkenByLight || mode == kLightenByLight)
    {
        return (LuminanceOf(below) <= LuminanceOf(above)) == (mode == kDarkenByLight) ? below : above;
    }
    if (mode == kLuminance)
    {
        const float luminance = LuminanceOf(below);
        const float factor = luminance > 0 ? LuminanceOf(above) / luminance : 0;
        return luminance > 0 ? Triple{below[0] * factor, below[1] * factor, below[2] * factor} : above;
    }
    return ForEach(below, above, [mode](float first, float second) { return Mix(mode, first, second); });
}

} // namespace

float ToLight(float value) noexcept
{
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

float ToScreen(float light) noexcept
{
    return light <= 0.0031308f ? light * 12.92f : 1.055f * std::pow(light, 1 / 2.4f) - 0.055f;
}

BlendRule BlendRule::Create(int mode, int blendSpace, int compositeSpace, int compositeMode) noexcept
{
    const auto spaceOf = [](int number, Space otherwise) {
        constexpr std::array kSpaces = {Space::Light, Space::Screen, Space::Lab, Space::Screen};
        return number >= 1 && number <= static_cast<int>(kSpaces.size()) ? kSpaces[static_cast<size_t>(number) - 1]
                                                                         : otherwise;
    };
    const bool isOld = mode >= 0 && mode <= kLastOldMode;
    BlendRule rule{.mode = isOld ? kNewModes[static_cast<size_t>(mode)] : mode, .isLimited = isOld};
    const bool isTone = rule.mode >= kHueOfTone && rule.mode <= kLightnessOfTone;
    rule.blend = spaceOf(blendSpace, isTone ? Space::Lab : Space::Screen);
    rule.composite = spaceOf(compositeSpace, isOld ? Space::Screen : Space::Light);
    const bool isKnown = compositeMode >= 1 && compositeMode <= 4;
    rule.area = isKnown ? static_cast<Area>(compositeMode - 1) : rule.mode == kNormal ? Area::Both : Area::Below;
    return rule;
}

void Blend(std::span<BlendPixel> below, std::span<const BlendPixel> above, const BlendRule& rule) noexcept
{
    const bool isNormal = rule.mode == kNormal || rule.mode > kErase || rule.mode < kOverlay;
    for (size_t i = 0; i < below.size(); ++i)
    {
        BlendPixel& target = below[i];
        const BlendPixel& source = above[i];
        const float common = source.opacity * target.opacity;
        if (rule.mode == kErase || rule.mode == kEraseColor)
        {
            target.opacity -= rule.mode == kErase ? common : 0;
            continue;
        }
        const bool isLowest = rule.mode == kBehind;
        const float onlyBelow =
            rule.area == BlendRule::Area::Both || rule.area == BlendRule::Area::Below ? target.opacity - common : 0;
        const float onlyAbove =
            rule.area == BlendRule::Area::Both || rule.area == BlendRule::Area::Above ? source.opacity - common : 0;
        const float opacity = common + onlyBelow + onlyAbove;
        if (opacity <= 0)
        {
            target.opacity = 0;
            continue;
        }
        if (source.opacity <= 0 && onlyAbove <= 0)
        {
            target.opacity = opacity;
            continue; // nearly all pixels are like this, or like the next ones
        }
        const Triple first = ToTriple(target);
        const Triple second = ToTriple(source);
        const Triple mixed =
            isNormal ? second
            : isLowest || common <= 0
                ? first
                : FromSpace(MixAll(rule, ToSpace(first, rule.blend), ToSpace(second, rule.blend)), rule.blend);
        Triple result = mixed;
        if (onlyBelow > 0 || onlyAbove > 0)
        {
            const Triple inBelow = ToSpace(first, rule.composite);
            const Triple inAbove = ToSpace(second, rule.composite);
            const Triple inBoth = ToSpace(mixed, rule.composite);
            for (size_t channel = 0; channel < result.size(); ++channel)
            {
                result[channel] =
                    (inBelow[channel] * onlyBelow + inAbove[channel] * onlyAbove + inBoth[channel] * common) / opacity;
            }
            result = FromSpace(result, rule.composite);
        }
        for (float& channel : result)
        {
            channel = rule.isLimited ? std::clamp(channel, 0.0f, 1.0f) : channel;
        }
        target = {result[0], result[1], result[2], opacity};
    }
}

} // namespace lc
