#include "pch.h"

#include "image/noise.h"
#include "image/picture.h"

#include <algorithm>
#include <cmath>
#include <mutex>

namespace lc
{
namespace
{

// The photo is taken apart into details of one pixel, of two, of four and of eight, and into what is left. Noise is in
// all of them, but nowhere much larger than on average. What clearly is larger has to be part of the scene.
constexpr int kScales = 4;
constexpr int kReach = 2 * ((1 << kScales) - 1); // how far away pixels can have an influence
constexpr int kPlanes = 3;                       // brightness, and how much bluer and redder everything is
constexpr int kClasses = 4;                      // from dark to bright, as noise is not the same everywhere

// How strong it is, for all of these.
using Levels = std::array<std::array<std::array<float, kClasses>, kScales>, kPlanes>;

struct Part
{
    int width = 0;
    int height = 0;
    std::array<std::vector<float>, kPlanes> planes;
};

// Beyond the edges, everything is repeated the other way round.
int Mirror(int place, int size) noexcept
{
    const int inside = place < 0 ? -place : place >= size ? 2 * (size - 1) - place : place;
    return std::clamp(inside, 0, size - 1);
}

void Read(const AVFrame& photo, int left, int top, int width, int height, Part& part)
{
    part.width = width;
    part.height = height;
    for (std::vector<float>& plane : part.planes)
    {
        plane.resize(size_t{1} * width * height);
    }
    for (int y = 0; y < height; ++y)
    {
        const uint8_t* row = photo.data[0] + ptrdiff_t{photo.linesize[0]} * Mirror(top + y, photo.height);
        const size_t start = size_t{1} * y * width;
        for (int x = 0; x < width; ++x)
        {
            const uint8_t* pixel = row + ptrdiff_t{4} * Mirror(left + x, photo.width);
            const float blue = pixel[0];
            const float red = pixel[2];
            const float brightness = 0.299f * red + 0.587f * static_cast<float>(pixel[1]) + 0.114f * blue;
            part.planes[0][start + x] = brightness;
            part.planes[1][start + x] = blue - brightness;
            part.planes[2][start + x] = red - brightness;
        }
    }
}

// Averages every pixel with others that are `step` and twice as far away, in both directions.
void Smooth(const std::vector<float>& source, std::vector<float>& target, std::vector<float>& between, int width,
            int height, int step)
{
    const auto mix = [](float middle, float near1, float near2, float far1, float far2) {
        return middle * 0.375f + (near1 + near2) * 0.25f + (far1 + far2) * 0.0625f;
    };
    between.resize(source.size());
    target.resize(source.size());
    for (int y = 0; y < height; ++y)
    {
        const float* from = source.data() + size_t{1} * y * width;
        float* to = between.data() + size_t{1} * y * width;
        const auto careful = [&](int first, int last) {
            for (int x = first; x < last; ++x)
            {
                to[x] = mix(from[x], from[Mirror(x - step, width)], from[Mirror(x + step, width)],
                            from[Mirror(x - 2 * step, width)], from[Mirror(x + 2 * step, width)]);
            }
        };
        const int inner = std::min(2 * step, width);
        const int outer = std::max(inner, width - 2 * step);
        careful(0, inner);
        for (int x = inner; x < outer; ++x)
        {
            to[x] = mix(from[x], from[x - step], from[x + step], from[x - 2 * step], from[x + 2 * step]);
        }
        careful(outer, width);
    }
    for (int y = 0; y < height; ++y)
    {
        const auto rowAt = [&](int row) { return between.data() + size_t{1} * Mirror(row, height) * width; };
        const float* middle = rowAt(y);
        const float* near1 = rowAt(y - step);
        const float* near2 = rowAt(y + step);
        const float* far1 = rowAt(y - 2 * step);
        const float* far2 = rowAt(y + 2 * step);
        float* to = target.data() + size_t{1} * y * width;
        for (int x = 0; x < width; ++x)
        {
            to[x] = mix(middle[x], near1[x], near2[x], far1[x], far2[x]);
        }
    }
}

// The number below which a share of all are, or nothing if there are too few to tell.
std::optional<float> LowerPart(std::vector<float>& values) noexcept
{
    constexpr size_t kEnough = 20;
    constexpr double kShare = 0.05;
    if (values.size() < kEnough)
    {
        return std::nullopt;
    }
    const auto place = values.begin() + static_cast<ptrdiff_t>(static_cast<double>(values.size()) * kShare);
    std::ranges::nth_element(values, place);
    return *place;
}

// Looks at small squares all over the photo. In the smoothest of them, there is nothing but noise.
Levels Measure(const AVFrame& photo)
{
    constexpr int kSamples = 8; // in a row, and as many rows of them
    constexpr int kSquare = 16;
    constexpr int kSide = 6 * kSquare;
    constexpr int kWhole = kSide + 2 * kReach;
    std::mutex mutex;
    std::array<std::array<std::array<std::vector<float>, kClasses>, kScales>, kPlanes> strengths;
    WorkOnParts(kSamples, [&](int row) noexcept {
        try
        {
            Part part;
            std::vector<float> rest;
            std::vector<float> next;
            std::vector<float> between;
            for (int sample = row * kSamples; sample < (row + 1) * kSamples; ++sample)
            {
                const int top = (photo.height - kSide) * (2 * (sample / kSamples) + 1) / (2 * kSamples);
                const int left = (photo.width - kSide) * (2 * (sample % kSamples) + 1) / (2 * kSamples);
                Read(photo, left - kReach, top - kReach, kWhole, kWhole, part);
                constexpr int kSquares = (kSide / kSquare) * (kSide / kSquare);
                const auto averageOf = [&](int square, const auto& valueAt) {
                    float sum = 0;
                    for (int i = 0; i < kSquare * kSquare; ++i)
                    {
                        const int y = kReach + square / (kSide / kSquare) * kSquare + i / kSquare;
                        const int x = kReach + square % (kSide / kSquare) * kSquare + i % kSquare;
                        sum += valueAt(size_t{1} * y * kWhole + x);
                    }
                    return sum / (kSquare * kSquare);
                };
                std::array<int, kSquares> classes{};
                for (int square = 0; square < kSquares; ++square)
                {
                    const float brightness = averageOf(square, [&](size_t place) { return part.planes[0][place]; });
                    const bool isMeasurable = brightness > 2 && brightness < 250; // or everything is cut off
                    classes[static_cast<size_t>(square)] =
                        isMeasurable ? std::min(static_cast<int>(brightness * kClasses / 256), kClasses - 1) : -1;
                }
                std::array<std::vector<float>, kScales> bright; // the details of the brightness
                for (size_t plane = 0; plane < kPlanes; ++plane)
                {
                    rest = part.planes[plane];
                    for (int scale = 0; scale < kScales; ++scale)
                    {
                        Smooth(rest, next, between, kWhole, kWhole, 1 << scale);
                        std::vector<float> details(rest.size());
                        std::ranges::transform(rest, next, details.begin(), std::minus());
                        const std::vector<float>& same = bright[static_cast<size_t>(scale)];
                        std::array<float, kSquares> found{};
                        for (int square = 0; square < kSquares; ++square)
                        {
                            float power =
                                averageOf(square, [&](size_t place) { return details[place] * details[place]; });
                            if (plane > 0)
                            {
                                // Something with a colour of its own has more of it where it is brighter.
                                const float together =
                                    averageOf(square, [&](size_t place) { return details[place] * same[place]; });
                                const float alone =
                                    averageOf(square, [&](size_t place) { return same[place] * same[place]; });
                                power -= together * together / std::max(alone, 1e-6f);
                            }
                            found[static_cast<size_t>(square)] = std::sqrt(std::max(power, 0.0f));
                        }
                        if (plane == 0)
                        {
                            bright[static_cast<size_t>(scale)] = std::move(details);
                        }
                        const std::scoped_lock lock(mutex);
                        for (int square = 0; square < kSquares; ++square)
                        {
                            if (const int kind = classes[static_cast<size_t>(square)]; kind >= 0)
                            {
                                strengths[plane][static_cast<size_t>(scale)][static_cast<size_t>(kind)].push_back(
                                    found[static_cast<size_t>(square)]);
                            }
                        }
                        rest.swap(next);
                    }
                }
            }
        }
        CATCH_LOG(); // then the photo keeps its grain
    });

    Levels levels{};
    for (size_t kind = 0; kind < kClasses; ++kind)
    {
        for (size_t plane = 0; plane < kPlanes; ++plane)
        {
            for (size_t scale = 0; scale < kScales; ++scale)
            {
                levels[plane][scale][kind] = LowerPart(strengths[plane][scale][kind]).value_or(-1.0f);
            }
        }
        // There may be leaves or hair everywhere. But those differ in brightness more than in colour, and are not only
        // as small as a pixel.
        const float fine = levels[0][0][kind];
        if (fine > 0)
        {
            const float coarse = levels[0][1][kind];
            const float byColor = std::max(levels[2][0][kind], levels[1][0][kind] * 0.6f) / 0.6f;
            const float bySize = std::sqrt(std::max(2 * fine * fine - coarse * coarse, 0.0f) / 1.8f);
            const float noise = std::min({fine, byColor, bySize});
            constexpr std::array<float, kScales> kUsual = {1.0f, 0.5f, 0.27f, 0.16f};
            for (size_t scale = 0; scale < kScales; ++scale)
            {
                float& level = levels[0][scale][kind];
                level = std::min(level * noise / fine, noise * kUsual[scale]);
            }
        }
    }
    // What nothing was found for is like the rest.
    for (auto& scales : levels)
    {
        for (auto& kinds : scales)
        {
            const float most = std::max(std::ranges::max(kinds), 0.0f);
            std::ranges::replace_if(kinds, [](float level) { return level < 0; }, most * 0.7f);
        }
    }
    return levels;
}

// From nothing for a level at which nobody sees it, to all that is possible.
float AmountFor(float level, float hardlyVisible, float clearlyVisible) noexcept
{
    return std::clamp((level - hardlyVisible) / (clearlyVisible - hardlyVisible), 0.0f, 1.0f);
}

} // namespace

FramePtr ReduceNoise(const AVFrame& photo, float* strongest)
{
    THROW_HR_IF(E_INVALIDARG, photo.format != AV_PIX_FMT_BGR0);
    constexpr int kSmallest = 400;
    if (photo.width < kSmallest || photo.height < kSmallest)
    {
        return nullptr;
    }
    const Levels levels = Measure(photo);
    if (strongest)
    {
        *strongest = std::ranges::max(levels[0][0]);
    }
    // A bit of grain looks natural, but not in colour. That a single pixel has another one is never seen in such a
    // photo.
    constexpr std::array<float, kScales> kForBrightness = {1.2f, 1.0f, 0.7f, 0.0f};
    constexpr std::array<float, kScales> kForColors = {16.0f, 5.0f, 4.0f, 3.5f};
    const float brightnessAmount = AmountFor(std::ranges::max(levels[0][0]), 2.5f, 4.5f);
    float mostInColor = 0;
    for (const size_t plane : {size_t{1}, size_t{2}})
    {
        mostInColor =
            std::max({mostInColor, std::ranges::max(levels[plane][0]), std::ranges::max(levels[plane][1]) * 1.3f});
    }
    const float colorAmount = AmountFor(mostInColor, 1.2f, 3.4f);
    if (brightnessAmount == 0 && colorAmount == 0)
    {
        return nullptr;
    }
    // The square of what is still noise, for every brightness.
    std::array<std::array<std::array<float, 256>, kScales>, kPlanes> limits{};
    for (size_t plane = 0; plane < kPlanes; ++plane)
    {
        for (size_t scale = 0; scale < kScales; ++scale)
        {
            const float strength =
                plane == 0 ? kForBrightness[scale] * brightnessAmount : kForColors[scale] * colorAmount;
            for (size_t i = 0; i < 256; ++i)
            {
                const float place = std::clamp(static_cast<float>(i) * kClasses / 256 - 0.5f, 0.0f, kClasses - 1.0f);
                const auto kind = std::min(static_cast<size_t>(place), size_t{kClasses - 2});
                const std::array<float, kClasses>& known = levels[plane][scale];
                const float level = known[kind] + (known[kind + 1] - known[kind]) * (place - static_cast<float>(kind));
                limits[plane][scale][i] = strength * strength * level * level;
            }
        }
    }

    FramePtr target = AllocateFrame();
    target->format = photo.format;
    target->width = photo.width;
    target->height = photo.height;
    ThrowIfAvFailed(av_frame_copy_props(target.get(), &photo));
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));
    std::atomic<HRESULT> failure{S_OK};
    WorkOnRows(photo.height, [&](int first, int last) noexcept {
        try
        {
            constexpr int kRows = 128; // at a time, so that not much memory is needed
            const int width = photo.width;
            Part part;
            std::vector<float> rest;
            std::vector<float> next;
            std::vector<float> between;
            std::vector<uint8_t> brightness;
            for (int top = first; top < last; top += kRows)
            {
                const int rows = std::min(kRows, last - top);
                const int height = rows + 2 * kReach;
                Read(photo, 0, top - kReach, width, height, part);
                Smooth(part.planes[0], rest, between, width, height, 1);
                Smooth(rest, next, between, width, height, 2);
                brightness.resize(next.size());
                std::ranges::transform(next, brightness.begin(), [](float value) {
                    return static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
                });
                const size_t begin = size_t{kReach} * width;
                const size_t end = begin + size_t{1} * rows * width;
                for (size_t plane = 0; plane < kPlanes; ++plane)
                {
                    if ((plane == 0 ? brightnessAmount : colorAmount) == 0)
                    {
                        continue;
                    }
                    std::vector<float>& result = part.planes[plane];
                    rest = result;
                    for (int scale = 0; scale < kScales; ++scale)
                    {
                        Smooth(rest, next, between, width, height, 1 << scale);
                        const std::array<float, 256>& limit = limits[plane][static_cast<size_t>(scale)];
                        for (size_t i = begin; i < end; ++i)
                        {
                            // Everything becomes smaller by as much as the noise in it probably is.
                            const float detail = rest[i] - next[i];
                            const float square = detail * detail;
                            result[i] -= detail * std::min(limit[brightness[i]] / std::max(square, 1e-6f), 1.0f);
                        }
                        rest.swap(next);
                    }
                }
                for (int y = 0; y < rows; ++y)
                {
                    uint8_t* pixel = target->data[0] + ptrdiff_t{target->linesize[0]} * (top + y);
                    const size_t start = begin + size_t{1} * y * width;
                    for (size_t i = start; i < start + static_cast<size_t>(width); ++i, pixel += 4)
                    {
                        const float bright = part.planes[0][i];
                        const float blue = bright + part.planes[1][i];
                        const float red = bright + part.planes[2][i];
                        const float green = (bright - 0.299f * red - 0.114f * blue) / 0.587f;
                        const auto store = [](float value) {
                            return static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
                        };
                        pixel[0] = store(blue);
                        pixel[1] = store(green);
                        pixel[2] = store(red);
                        pixel[3] = 255;
                    }
                }
            }
        }
        catch (...)
        {
            failure = wil::ResultFromCaughtException();
        }
    });
    THROW_IF_FAILED(failure.load());
    return target;
}

} // namespace lc
