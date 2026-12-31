#include "pch.h"

#include "image/camera_look.h"
#include "image/picture.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace lc
{
namespace
{

constexpr int kLongerSide = 256; // of the pictures that are compared
constexpr size_t kCurvePoints = 4097;
constexpr float kNothing = 1e-6f;
constexpr Matrix kSame = {1, 0, 0, 0, 1, 0, 0, 0, 1};

using Color = std::array<float, 3>;

struct Rows
{
    int first = 0;
    int count = 0;
};

// One number for every pixel.
struct Plane
{
    int width = 0;
    int height = 0;
    std::vector<float> values;
};

// Which part of two pictures both show. Small ones often have black bars above and below, so that all have the same
// shape. And a camera may have been told to cut its photos.
std::pair<Rows, Rows> CommonRows(const LightPicture& first, const LightPicture& second) noexcept
{
    constexpr double kTolerance = 1.02;
    const auto shapeOf = [](const LightPicture& picture) {
        return static_cast<double>(picture.width) / picture.height;
    };
    const auto cut = [](const LightPicture& picture, double shape) {
        const int rows = std::clamp(static_cast<int>(std::lround(picture.width / shape)), 1, picture.height);
        return Rows{(picture.height - rows) / 2, rows};
    };
    std::pair result{Rows{0, first.height}, Rows{0, second.height}};
    if (shapeOf(first) * kTolerance < shapeOf(second))
    {
        result.first = cut(first, shapeOf(second));
    }
    else if (shapeOf(second) * kTolerance < shapeOf(first))
    {
        result.second = cut(second, shapeOf(first));
    }
    return result;
}

const float* PixelOf(const LightPicture& picture, int x, int y) noexcept
{
    return picture.values.data() + (size_t{1} * y * picture.width + x) * 3;
}

// Another size of some rows: the average of all pixels when there are fewer afterwards.
LightPicture Resize(const LightPicture& source, Rows rows, int width, int height)
{
    LightPicture result{.width = width, .height = height};
    result.values.resize(size_t{3} * width * height);
    const double stepX = static_cast<double>(source.width) / width;
    const double stepY = static_cast<double>(rows.count) / height;
    float* target = result.values.data();
    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x, target += 3)
        {
            Color sum{};
            if (stepX < 1 || stepY < 1)
            {
                const double placeX = std::clamp((x + 0.5) * stepX - 0.5, 0.0, source.width - 1.0);
                const double placeY = std::clamp((y + 0.5) * stepY - 0.5, 0.0, rows.count - 1.0);
                const int left = static_cast<int>(placeX);
                const int top = static_cast<int>(placeY);
                for (int i = 0; i < 4; ++i)
                {
                    const double shareX = i % 2 == 0 ? 1 - (placeX - left) : placeX - left;
                    const double shareY = i < 2 ? 1 - (placeY - top) : placeY - top;
                    const float* pixel = PixelOf(source, std::min(left + i % 2, source.width - 1),
                                                 rows.first + std::min(top + i / 2, rows.count - 1));
                    for (size_t channel = 0; channel < 3; ++channel)
                    {
                        sum[channel] += static_cast<float>(shareX * shareY) * pixel[channel];
                    }
                }
            }
            else
            {
                const int left = static_cast<int>(x * stepX);
                const int right = std::clamp(static_cast<int>((x + 1) * stepX), left + 1, source.width);
                const int top = static_cast<int>(y * stepY);
                const int bottom = std::clamp(static_cast<int>((y + 1) * stepY), top + 1, rows.count);
                for (int row = top; row < bottom; ++row)
                {
                    const float* pixel = PixelOf(source, left, rows.first + row);
                    for (int column = left; column < right; ++column, pixel += 3)
                    {
                        for (size_t channel = 0; channel < 3; ++channel)
                        {
                            sum[channel] += pixel[channel];
                        }
                    }
                }
                const float count = static_cast<float>((right - left) * (bottom - top));
                std::ranges::for_each(sum, [&](float& channel) { channel /= count; });
            }
            std::ranges::copy(sum, target);
        }
    }
    return result;
}

Color Transform(const Matrix& matrix, const float* color) noexcept
{
    Color result{};
    for (size_t row = 0; row < 3; ++row)
    {
        result[row] = static_cast<float>(matrix[3 * row] * color[0] + matrix[3 * row + 1] * color[1] +
                                         matrix[3 * row + 2] * color[2]);
    }
    return result;
}

// What nobody can see is nothing.
LightPicture Transform(const Matrix& matrix, const LightPicture& source)
{
    LightPicture result = source;
    for (size_t i = 0; i + 3 <= result.values.size(); i += 3)
    {
        const Color color = Transform(matrix, &source.values[i]);
        std::ranges::transform(color, &result.values[i], [](float channel) { return std::max(channel, 0.0f); });
    }
    return result;
}

float LuminanceOf(const float* color) noexcept
{
    return 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
}

// How a screen is told how bright a pixel has to be, in steps that look even.
float ToScreen(float light) noexcept
{
    const float inside = std::clamp(light, 0.0f, 1.0f);
    return inside <= 0.0031308f ? inside * 12.92f : 1.055f * std::pow(inside, 1 / 2.4f) - 0.055f;
}

float ToLight(float number) noexcept
{
    return number <= 0.04045f ? number / 12.92f : std::pow((number + 0.055f) / 1.055f, 2.4f);
}

float OnCurve(std::span<const float> curve, float light) noexcept
{
    const float place = std::clamp(light, 0.0f, 1.0f) * static_cast<float>(curve.size() - 1);
    const size_t index = std::min(static_cast<size_t>(place), curve.size() - 2);
    return curve[index] + (curve[index + 1] - curve[index]) * (place - static_cast<float>(index));
}

// How much light it takes for a certain brightness.
float BeforeCurve(std::span<const float> curve, float brightness) noexcept
{
    const auto next = std::ranges::upper_bound(curve.begin() + 1, curve.end() - 1, brightness);
    const float low = *(next - 1);
    const float rise = *next - low;
    const float share = rise > 0 ? std::clamp((brightness - low) / rise, 0.0f, 1.0f) : 0;
    return (static_cast<float>(next - 1 - curve.begin()) + share) / static_cast<float>(curve.size() - 1);
}

float MedianOf(std::vector<float>& values) noexcept
{
    if (values.empty())
    {
        return 0;
    }
    const auto middle = values.begin() + static_cast<ptrdiff_t>(values.size() / 2);
    std::ranges::nth_element(values, middle);
    return *middle;
}

// The numbers below which certain shares of all are, from the lowest to the highest.
class Shares
{
public:
    Shares()
    {
        constexpr int kEven = 256;
        for (int i = 1; i < kEven; ++i)
        {
            m_levels.push_back(static_cast<double>(i) / kEven);
        }
        // Lamps and the like are bright, but small.
        for (double rest = 0.5 / kEven; rest > 1e-5; rest /= 2)
        {
            m_levels.push_back(1 - rest);
        }
    }

    std::vector<float> Of(const std::vector<uint32_t>& histogram) const
    {
        const uint64_t all = std::accumulate(histogram.begin(), histogram.end(), uint64_t{0});
        std::vector<float> result;
        uint64_t seen = 0;
        size_t place = 0;
        for (const double level : m_levels)
        {
            const auto wanted = static_cast<uint64_t>(level * static_cast<double>(all));
            while (place + 1 < histogram.size() && seen + histogram[place] <= wanted)
            {
                seen += histogram[place++];
            }
            const double inside = histogram[place] > 0 ? static_cast<double>(wanted - seen) / histogram[place] : 0;
            result.push_back(static_cast<float>((static_cast<double>(place) + std::clamp(inside, 0.0, 1.0)) /
                                                static_cast<double>(histogram.size())));
        }
        return result;
    }

private:
    std::vector<double> m_levels;
};

constexpr size_t kSteps = 1 << 16;

size_t StepOf(float light) noexcept
{
    return std::min(static_cast<size_t>(std::clamp(light, 0.0f, 1.0f) * kSteps), kSteps - 1);
}

// What is known about a curve may contradict itself, because a camera does not treat all colours in the same way. Then
// there are steps in it, and in a sky with a little noise, everybody would see them. This makes slopes of them.
std::vector<float> WithoutSteps(const std::vector<float>& curve)
{
    // As it looks on a screen
    constexpr int kLevels = 256;
    constexpr double kWidth = 8;
    constexpr int kReach = 3 * static_cast<int>(kWidth);
    std::array<float, kLevels> seen{};
    for (int i = 0; i < kLevels; ++i)
    {
        seen[static_cast<size_t>(i)] = ToScreen(OnCurve(curve, ToLight(static_cast<float>(i) / (kLevels - 1))));
    }
    // Black and white stay what they are.
    const auto at = [&](int level) {
        const auto inside = static_cast<size_t>(level < 0          ? -level
                                                : level >= kLevels ? 2 * (kLevels - 1) - level
                                                                   : level);
        return level < 0          ? 2 * seen.front() - seen[inside]
               : level >= kLevels ? 2 * seen.back() - seen[inside]
                                  : seen[inside];
    };
    std::array<float, kLevels> smooth{};
    for (int i = 0; i < kLevels; ++i)
    {
        double sum = 0;
        double weights = 0;
        for (int j = -kReach; j <= kReach; ++j)
        {
            const double weight = std::exp(-0.5 * j * j / (kWidth * kWidth));
            sum += weight * at(i + j);
            weights += weight;
        }
        smooth[static_cast<size_t>(i)] = static_cast<float>(sum / weights);
    }
    std::vector<float> result(curve.size());
    for (size_t i = 0; i < result.size(); ++i)
    {
        const float light = static_cast<float>(i) / static_cast<float>(result.size() - 1);
        result[i] = std::clamp(ToLight(OnCurve(smooth, ToScreen(light))), 0.0f, 1.0f);
    }
    result.front() = curve.front();
    result.back() = curve.back();
    return result;
}

// A curve through some points, in even steps. The points have to be in order, and nothing becomes darker when there is
// more light.
std::vector<float> CurveThrough(const std::vector<std::pair<float, float>>& known)
{
    std::vector<std::pair<float, float>> points{{0.0f, 0.0f}};
    for (const auto& [light, brightness] : known)
    {
        constexpr float kApart = 1e-4f;
        if (light > points.back().first + kApart && light < 1 - kApart)
        {
            points.emplace_back(light, std::max(brightness, points.back().second));
        }
    }
    points.emplace_back(1.0f, 1.0f); // nothing is brighter than what the sensor could not measure

    std::vector<float> curve(kCurvePoints);
    size_t next = 1;
    for (size_t i = 0; i < kCurvePoints; ++i)
    {
        const float light = static_cast<float>(i) / (kCurvePoints - 1);
        while (next + 1 < points.size() && points[next].first < light)
        {
            ++next;
        }
        const auto& [x0, y0] = points[next - 1];
        const auto& [x1, y1] = points[next];
        curve[i] = std::clamp(y0 + (y1 - y0) * (light - x0) / (x1 - x0), 0.0f, 1.0f);
    }
    return WithoutSteps(curve);
}

// If the darkest tenth of both pictures belongs together, and the next one, and so on, this is what has happened to the
// light. It does not matter where in the picture everything is.
std::vector<float> CurveBetween(const std::vector<uint32_t>& sensor, const std::vector<uint32_t>& finished)
{
    static const Shares shares;
    const std::vector<float> from = shares.Of(sensor);
    const std::vector<float> to = shares.Of(finished);
    std::vector<std::pair<float, float>> points(from.size());
    std::ranges::transform(from, to, points.begin(),
                           [](float light, float brightness) { return std::pair(light, brightness); });
    return CurveThrough(points);
}

// The same when it is known what belongs together: how bright most places are that got a certain amount of light.
std::vector<float> CurveBetween(std::vector<std::pair<float, float>> places)
{
    std::ranges::sort(places, {}, &std::pair<float, float>::first);
    constexpr size_t kParts = 200;
    const size_t size = std::max<size_t>(places.size() / kParts, 1);
    struct Level
    {
        double light = 0;
        double brightness = 0;
        double count = 0;
    };
    std::vector<Level> levels;
    std::vector<float> values;
    for (size_t begin = 0; begin + size <= places.size(); begin += size)
    {
        const std::span part(places.data() + begin, size);
        values.clear();
        double light = 0;
        for (const auto& [x, y] : part)
        {
            light += x;
            values.push_back(y);
        }
        levels.push_back({light / static_cast<double>(size), MedianOf(values), 1});
        // Where it would fall, it is even.
        while (levels.size() > 1 && levels[levels.size() - 2].brightness > levels.back().brightness)
        {
            const Level last = levels.back();
            levels.pop_back();
            Level& before = levels.back();
            const double count = before.count + last.count;
            before.light = (before.light * before.count + last.light * last.count) / count;
            before.brightness = (before.brightness * before.count + last.brightness * last.count) / count;
            before.count = count;
        }
    }
    std::vector<std::pair<float, float>> points(levels.size());
    std::ranges::transform(levels, points.begin(), [](const Level& level) {
        return std::pair(static_cast<float>(level.light), static_cast<float>(level.brightness));
    });
    return CurveThrough(points);
}

Plane BrightnessOf(const LightPicture& picture)
{
    Plane result{.width = picture.width, .height = picture.height};
    result.values.resize(picture.values.size() / 3);
    for (size_t i = 0; i < result.values.size(); ++i)
    {
        result.values[i] = ToScreen(LuminanceOf(&picture.values[3 * i]));
    }
    return result;
}

Plane Blur(const Plane& source, double sigma)
{
    const int reach = std::max(1, static_cast<int>(std::ceil(3 * sigma)));
    std::vector<float> weights(static_cast<size_t>(reach) + 1);
    float sum = 0;
    for (int i = 0; i <= reach; ++i)
    {
        weights[static_cast<size_t>(i)] = static_cast<float>(std::exp(-0.5 * i * i / (sigma * sigma)));
        sum += weights[static_cast<size_t>(i)] * (i == 0 ? 1.0f : 2.0f);
    }
    std::ranges::for_each(weights, [&](float& weight) { weight /= sum; });

    Plane result = source;
    Plane between = source;
    const auto smooth = [&](const Plane& from, Plane& to, int stepX, int stepY) {
        for (int y = 0; y < from.height; ++y)
        {
            for (int x = 0; x < from.width; ++x)
            {
                float value = 0;
                for (int i = -reach; i <= reach; ++i)
                {
                    const int column = std::clamp(x + i * stepX, 0, from.width - 1);
                    const int row = std::clamp(y + i * stepY, 0, from.height - 1);
                    value +=
                        weights[static_cast<size_t>(std::abs(i))] * from.values[size_t{1} * row * from.width + column];
                }
                to.values[size_t{1} * y * from.width + x] = value;
            }
        }
    };
    smooth(source, between, 1, 0);
    smooth(between, result, 0, 1);
    return result;
}

// The place of a pixel, with the middle at zero and the corners at a distance of 1.
struct Place
{
    double x = 0;
    double y = 0;
    double square = 0; // of the distance
};

class Places
{
public:
    Places(int width, int height)
        : m_width(width), m_height(height), m_half(std::hypot(width, height) / 2), m_places(size_t{1} * width * height)
    {
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                Place& place = m_places[size_t{1} * y * width + x];
                place.x = (x + 0.5 - width / 2.0) / m_half;
                place.y = (y + 0.5 - height / 2.0) / m_half;
                place.square = place.x * place.x + place.y * place.y;
            }
        }
    }

    int Width() const noexcept { return m_width; }
    int Height() const noexcept { return m_height; }
    size_t Count() const noexcept { return m_places.size(); }
    const Place& operator[](size_t index) const noexcept { return m_places[index]; }
    double Half() const noexcept { return m_half; }

    // Where in the numbers of a picture a place is, or nothing when it is outside.
    struct Spot
    {
        size_t index = 0;
        float shareX = 0;
        float shareY = 0;
        bool isInside = false;
    };
    Spot SpotAt(double x, double y) const noexcept
    {
        const double column = x * m_half + m_width / 2.0 - 0.5;
        const double row = y * m_half + m_height / 2.0 - 0.5;
        if (!(column >= 0 && row >= 0 && column < m_width - 1 && row < m_height - 1))
        {
            return {};
        }
        const int left = static_cast<int>(column);
        const int top = static_cast<int>(row);
        return {size_t{1} * top * m_width + left, static_cast<float>(column - left), static_cast<float>(row - top),
                true};
    }
    float ValueAt(const float* values, const Spot& spot, size_t channels = 1) const noexcept
    {
        const float* above = values + spot.index * channels;
        const float* below = above + m_width * channels;
        const float first = above[0] + (above[channels] - above[0]) * spot.shareX;
        const float second = below[0] + (below[channels] - below[0]) * spot.shareX;
        return first + (second - first) * spot.shareY;
    }

private:
    int m_width;
    int m_height;
    double m_half;
    std::vector<Place> m_places;
};

double ScaleAt(const std::array<double, 3>& lens, double square) noexcept
{
    return lens[0] + (lens[1] + lens[2] * square) * square;
}

// How well two pictures agree when one of them is bent, from -1 to 1. Nothing if hardly anything is left of it.
std::optional<double> LikenessOf(const Plane& sensor, const Plane& finished, const Places& places,
                                 const std::array<double, 3>& lens)
{
    double count = 0;
    std::array<double, 5> sums{};
    for (size_t i = 0; i < places.Count(); ++i)
    {
        const double scale = ScaleAt(lens, places[i].square);
        const Places::Spot spot = places.SpotAt(places[i].x * scale, places[i].y * scale);
        if (spot.isInside)
        {
            const double a = places.ValueAt(sensor.values.data(), spot);
            const double b = finished.values[i];
            const std::array<double, 5> products = {a, b, a * a, b * b, a * b};
            std::ranges::transform(sums, products, sums.begin(), std::plus());
            ++count;
        }
    }
    if (count * 2 < static_cast<double>(places.Count()))
    {
        return std::nullopt;
    }
    const double first = sums[2] - sums[0] * sums[0] / count;
    const double second = sums[3] - sums[1] * sums[1] / count;
    const double both = sums[4] - sums[0] * sums[1] / count;
    return first > 1e-9 && second > 1e-9 ? both / std::sqrt(first * second) : 0;
}

std::optional<Vector> Solve(const Matrix& matrix, const Vector& vector) noexcept
{
    // The numbers in the rows can be very different in size.
    Vector scale{};
    for (size_t i = 0; i < 3; ++i)
    {
        if (!(matrix[4 * i] > 0))
        {
            return std::nullopt;
        }
        scale[i] = 1 / std::sqrt(matrix[4 * i]);
    }
    const auto inverse = Invert(Multiply(Diagonal(scale), Multiply(matrix, Diagonal(scale))));
    if (!inverse)
    {
        return std::nullopt;
    }
    return Multiply(Diagonal(scale), Multiply(*inverse, Multiply(Diagonal(scale), vector)));
}

// Leaves only what is small. In both pictures, large parts may be brighter or darker than they should be, and that says
// nothing about where they are.
Plane Flatten(const Plane& source)
{
    constexpr double kLargePart = 10; // of the longer side
    Plane result = Blur(source, std::max(source.width, source.height) / kLargePart);
    std::ranges::transform(source.values, result.values, result.values.begin(), std::minus());
    return result;
}

// Finds out how the camera has bent the photo to make straight lines straight. This begins with blurred pictures, in
// which also what is far apart overlaps, and improves the numbers step by step with the way everything changes when
// they do. What cannot be seen in the picture stays as it usually is.
std::array<double, 3> Bend(const Plane& sensor, const Plane& finished, const Places& places, double start)
{
    constexpr std::array<double, 3> kUsual = {1, 0, 0};
    constexpr std::array<double, 3> kTolerance = {0.05, 0.12, 0.05};
    constexpr int kMostSteps = 10;
    std::array<double, 3> lens = {1 - start / 2, start, 0};
    const int width = sensor.width;
    std::vector<float> errors;
    for (const double part : {50.0, 100.0, 200.0, 400.0})
    {
        const double sigma = std::max(width, sensor.height) / part;
        const Plane from = Blur(sensor, sigma);
        const Plane to = Blur(finished, sigma);
        Plane slopeX = from;
        Plane slopeY = from;
        for (int y = 0; y < from.height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const auto at = [&](int column, int row) {
                    return from.values[size_t{1} * std::clamp(row, 0, from.height - 1) * width +
                                       std::clamp(column, 0, width - 1)];
                };
                slopeX.values[size_t{1} * y * width + x] = (at(x + 1, y) - at(x - 1, y)) / 2;
                slopeY.values[size_t{1} * y * width + x] = (at(x, y + 1) - at(x, y - 1)) / 2;
            }
        }
        for (int step = 0; step < kMostSteps; ++step)
        {
            // The light does not have to be the same.
            double both = 0;
            double own = 0;
            for (size_t i = 0; i < places.Count(); ++i)
            {
                const double scale = ScaleAt(lens, places[i].square);
                const Places::Spot spot = places.SpotAt(places[i].x * scale, places[i].y * scale);
                if (spot.isInside)
                {
                    const double value = places.ValueAt(from.values.data(), spot);
                    both += value * to.values[i];
                    own += value * value;
                }
            }
            const double gain = own > 0 ? both / own : 1;
            const auto errorAt = [&](size_t i, const Places::Spot& spot) {
                return to.values[i] - gain * places.ValueAt(from.values.data(), spot);
            };
            errors.clear();
            for (size_t i = 0; i < places.Count(); i += 3)
            {
                const double scale = ScaleAt(lens, places[i].square);
                const Places::Spot spot = places.SpotAt(places[i].x * scale, places[i].y * scale);
                if (spot.isInside)
                {
                    errors.push_back(static_cast<float>(std::abs(errorAt(i, spot))));
                }
            }
            const double usual = MedianOf(errors) * 2.5 + 0.002;
            Matrix normal{};
            Vector right{};
            for (size_t i = 0; i < places.Count(); ++i)
            {
                const Place& place = places[i];
                const double scale = ScaleAt(lens, place.square);
                const Places::Spot spot = places.SpotAt(place.x * scale, place.y * scale);
                if (!spot.isInside)
                {
                    continue;
                }
                const double error = errorAt(i, spot);
                const double weight = 1 / (1 + error * error / (usual * usual)); // things that have moved do not count
                const double slope = (places.ValueAt(slopeX.values.data(), spot) * place.x +
                                      places.ValueAt(slopeY.values.data(), spot) * place.y) *
                                     places.Half();
                const Vector change = {slope, slope * place.square, slope * place.square * place.square};
                for (size_t row = 0; row < 3; ++row)
                {
                    for (size_t column = 0; column < 3; ++column)
                    {
                        normal[3 * row + column] += weight * change[row] * change[column];
                    }
                    right[row] += weight * change[row] * error;
                }
            }
            // Neighbours in a blurred picture say the same.
            const double evidence = 1 / (usual * usual * (1 + 4 * sigma * sigma));
            for (size_t i = 0; i < 3; ++i)
            {
                const double strictness = 1 / (kTolerance[i] * kTolerance[i]);
                for (size_t column = 0; column < 3; ++column)
                {
                    normal[3 * i + column] *= evidence;
                }
                normal[4 * i] += strictness;
                right[i] = right[i] * evidence + (kUsual[i] - lens[i]) * strictness;
            }
            const auto change = Solve(normal, right);
            if (!change)
            {
                break;
            }
            double largest = 0;
            for (size_t i = 0; i < 3; ++i)
            {
                constexpr double kLongestStep = 0.05;
                const double change1 = std::clamp((*change)[i], -kLongestStep, kLongestStep);
                lens[i] += change1;
                largest = std::max(largest, std::abs(change1));
            }
            if (largest < 2e-5)
            {
                break;
            }
        }
    }
    return lens;
}

// How much brighter the corners have to become, seen from what is left between two pictures. Never darker: no lens does
// that.
class Shading
{
public:
    double GainAt(double square) const noexcept { return std::exp((m_powers[0] + m_powers[1] * square) * square); }
    const std::array<double, 2>& Powers() const noexcept { return m_powers; }

    struct Sample
    {
        float square = 0;
        float error = 0; // the logarithm of what the gain has to be multiplied by
    };
    void Improve(const std::vector<Sample>& samples)
    {
        std::vector<float> values(samples.size());
        std::ranges::transform(samples, values.begin(), &Sample::error);
        const float middle = MedianOf(values);
        std::ranges::transform(samples, values.begin(),
                               [&](const Sample& sample) { return std::abs(sample.error - middle); });
        const double usual = MedianOf(values) * 2.5 + 0.02;
        Matrix normal{};
        Vector right{};
        for (const Sample& sample : samples)
        {
            const double distance = (sample.error - middle) / usual;
            const double weight = 1 / (1 + distance * distance);
            const double square = sample.square;
            const Vector basis = {1, square, square * square};
            for (size_t row = 0; row < 3; ++row)
            {
                for (size_t column = 0; column < 3; ++column)
                {
                    normal[3 * row + column] += weight * basis[row] * basis[column];
                }
                right[row] += weight * basis[row] * sample.error;
            }
        }
        normal[4] += normal[0] * 0.01;
        normal[8] += normal[0] * 0.01;
        const auto change = Solve(normal, right);
        if (!change)
        {
            return;
        }
        m_powers[0] += (*change)[1];
        m_powers[1] += (*change)[2];
        const double middleGain = m_powers[0] + m_powers[1] * 0.5;
        const double cornerGain = m_powers[0] + m_powers[1];
        constexpr double kMost = 2; // seven times as much light
        if (middleGain < 0 || cornerGain < 0 || cornerGain > kMost)
        {
            m_powers = {std::clamp(cornerGain, 0.0, kMost), 0};
        }
    }

private:
    std::array<double, 2> m_powers{};
};

// The average colours of small parts of a picture. Those that are not whole are less than nothing.
std::vector<Color> Mosaic(const std::vector<Color>& pixels, int width, int height)
{
    constexpr int kParts = 36;
    const int size = std::max(1, std::max(width, height) / kParts);
    std::vector<Color> result;
    for (int top = 0; top + size <= height; top += size)
    {
        for (int left = 0; left + size <= width; left += size)
        {
            Color sum{};
            bool isWhole = true;
            for (int i = 0; i < size * size; ++i)
            {
                const size_t index = size_t{1} * (top + i / size) * width + left + i % size;
                isWhole = isWhole && pixels[index][0] >= 0;
                std::ranges::transform(sum, pixels[index], sum.begin(), std::plus());
            }
            std::ranges::for_each(sum, [&](float& channel) { channel /= static_cast<float>(size * size); });
            result.push_back(isWhole ? sum : Color{-1, -1, -1});
        }
    }
    return result;
}

float AverageOf(const Color& color) noexcept
{
    return (color[0] + color[1] + color[2]) / 3;
}

// The colours the maker likes, as a matrix that leaves grey as it is. A picture without colours was meant to have none.
// When there is little to be seen, not much is changed.
Matrix ColorsBetween(const std::vector<Color>& developed, const std::vector<Color>& finished)
{
    // First, how colourful everything has to be.
    double own = 0;
    double both = 0;
    double theirs = 0;
    const auto weightOf = [](const Color& color) { return 1 / (0.05 + AverageOf(color)); };
    size_t count = 0;
    for (size_t i = 0; i < developed.size(); ++i)
    {
        if (developed[i][0] < 0)
        {
            continue;
        }
        ++count;
        const double weight = weightOf(finished[i]) * weightOf(finished[i]);
        for (size_t channel = 0; channel < 3; ++channel)
        {
            const double a = developed[i][channel] - AverageOf(developed[i]);
            const double b = finished[i][channel] - AverageOf(finished[i]);
            own += weight * a * a;
            both += weight * a * b;
            theirs += weight * b * b;
        }
    }
    if (count == 0)
    {
        return kSame;
    }
    const double doubt = 0.002 * static_cast<double>(count);
    const bool isGrey = theirs < 0.0004 * static_cast<double>(count) && theirs < own / 50;
    const double colorfulness = isGrey ? 0 : std::clamp((both + doubt) / (own + doubt), 0.0, 2.0);
    Matrix expected{};
    constexpr std::array<double, 3> kLuminance = {0.2126, 0.7152, 0.0722};
    for (size_t i = 0; i < expected.size(); ++i)
    {
        expected[i] = kLuminance[i % 3] * (1 - colorfulness) + (i % 4 == 0 ? colorfulness : 0);
    }
    if (isGrey)
    {
        return expected;
    }

    Matrix normal{};
    std::array<Vector, 3> right{};
    for (size_t i = 0; i < developed.size(); ++i)
    {
        if (developed[i][0] < 0)
        {
            continue;
        }
        const double weight = weightOf(finished[i]) * weightOf(finished[i]);
        const Color guess = Transform(expected, developed[i].data());
        Vector basis{};
        for (size_t channel = 0; channel < 3; ++channel)
        {
            basis[channel] = developed[i][channel] - AverageOf(developed[i]);
        }
        for (size_t row = 0; row < 3; ++row)
        {
            for (size_t column = 0; column < 3; ++column)
            {
                normal[3 * row + column] += weight * basis[row] * basis[column];
                right[row][column] += weight * (finished[i][row] - guess[row]) * basis[column];
            }
        }
    }
    for (size_t i = 0; i < 3; ++i)
    {
        normal[4 * i] += doubt;
    }
    Matrix result = expected;
    for (size_t row = 0; row < 3; ++row)
    {
        const auto change = Solve(normal, right[row]);
        if (!change)
        {
            return expected;
        }
        const double average = ((*change)[0] + (*change)[1] + (*change)[2]) / 3;
        for (size_t column = 0; column < 3; ++column)
        {
            result[3 * row + column] += (*change)[column] - average;
        }
    }
    const bool isUsable = std::ranges::all_of(result, [](double element) { return std::abs(element) < 4; });
    return isUsable ? result : expected;
}

// Two pictures of the same size, one of what the sensor has seen, and one of what the camera has made of it.
class Comparison
{
public:
    Comparison(const LightPicture& sensor, const LightPicture& finished, const SensorColors& colors)
        : m_sensor(sensor), m_finished(finished), m_finishedWide(Transform(*Invert(WideToScreen()), finished)),
          m_colors(colors), m_places(sensor.width, sensor.height)
    {
    }

    // How the camera may have bent the photo. The most probable one comes first.
    std::vector<std::array<double, 3>> FindLenses() const;
    // What else it has done if it was this way.
    CameraLook LookThrough(const std::array<double, 3>& lens) const;

private:
    const LightPicture& m_sensor;
    const LightPicture& m_finished;
    const LightPicture m_finishedWide;
    const SensorColors m_colors;
    const Places m_places;
};

std::vector<std::array<double, 3>> Comparison::FindLenses() const
{
    // As far as that is known without the lens.
    std::vector<uint32_t> histogram(kSteps);
    std::vector<uint32_t> finishedHistogram(kSteps);
    LightPicture seen = m_sensor;
    std::ranges::for_each(seen.values, [](float& light) { light = std::min(light, 1.0f); });
    const LightPicture wide = Transform(m_colors.toWide, seen);
    std::ranges::for_each(wide.values, [&](float light) { ++histogram[StepOf(light)]; });
    std::ranges::for_each(m_finishedWide.values, [&](float light) { ++finishedHistogram[StepOf(light)]; });
    const std::vector<float> curve = CurveBetween(histogram, finishedHistogram);
    LightPicture toned = wide;
    const Matrix toScreen = WideToScreen();
    for (size_t i = 0; i < m_places.Count(); ++i)
    {
        Color color{wide.values[3 * i], wide.values[3 * i + 1], wide.values[3 * i + 2]};
        ApplyCurve(curve, color);
        std::ranges::copy(Transform(toScreen, color.data()), &toned.values[3 * i]);
    }

    // The large parts tell more when there are few details, and the details when both are not equally bright.
    const Plane brightness = BrightnessOf(toned);
    const Plane finishedBrightness = BrightnessOf(m_finished);
    const std::array<std::pair<Plane, Plane>, 2> pairs = {
        std::pair(brightness, finishedBrightness),
        std::pair(Flatten(brightness), Flatten(finishedBrightness)),
    };
    struct Candidate
    {
        std::array<double, 3> lens = {1, 0, 0};
        double likeness = -1;
    };
    constexpr std::array<double, 3> kStarts = {0.0, -0.08, -0.2};
    std::array<Candidate, pairs.size() * kStarts.size()> candidates;
    WorkOnParts(static_cast<int>(candidates.size()), [&](int part) noexcept {
        try
        {
            constexpr double kSharpness = kLongerSide / 400.0;
            const auto i = static_cast<size_t>(part);
            const auto& [from, to] = pairs[i / kStarts.size()];
            const Plane sharp = Blur(from, kSharpness);
            const Plane finishedSharp = Blur(to, kSharpness);
            Candidate& candidate = candidates[i];
            candidate.likeness = LikenessOf(sharp, finishedSharp, m_places, candidate.lens).value_or(-1);
            const std::array<double, 3> lens = Bend(from, to, m_places, kStarts[i % kStarts.size()]);
            if (const auto likeness = LikenessOf(sharp, finishedSharp, m_places, lens);
                likeness && *likeness > candidate.likeness)
            {
                candidate = {lens, *likeness};
            }
        }
        CATCH_LOG(); // the others may be better anyway
    });

    std::vector<std::array<double, 3>> result;
    for (size_t i = 0; i < pairs.size(); ++i)
    {
        const auto part = std::span(candidates).subspan(i * kStarts.size(), kStarts.size());
        const std::array<double, 3>& best = std::ranges::max_element(part, {}, &Candidate::likeness)->lens;
        const bool isNew = std::ranges::none_of(result, [&](const std::array<double, 3>& known) {
            return std::ranges::all_of(std::array{0.0, 0.25, 0.5, 1.0}, [&](double square) {
                return std::abs(ScaleAt(known, square) - ScaleAt(best, square)) < 0.002;
            });
        });
        if (isNew)
        {
            result.push_back(best);
        }
    }
    return result;
}

CameraLook Comparison::LookThrough(const std::array<double, 3>& lens) const
{
    static const Matrix toScreen = WideToScreen();
    CameraLook look;
    look.lens = lens;
    // From here on, both pictures have the same shape. What is not in both is left out.
    struct Pixel
    {
        size_t index = 0;
        float square = 0; // of the distance from the middle, on the sensor
        Color light{};
        Color finished{};
        Color finishedWide{};
    };
    std::vector<Pixel> pixels;
    pixels.reserve(m_places.Count());
    std::vector<uint32_t> histogram(kSteps);
    std::vector<uint32_t> finishedHistogram(kSteps);
    for (size_t i = 0; i < m_places.Count(); ++i)
    {
        const double scale = ScaleAt(lens, m_places[i].square);
        const Places::Spot spot = m_places.SpotAt(m_places[i].x * scale, m_places[i].y * scale);
        if (!spot.isInside)
        {
            continue;
        }
        Pixel pixel{.index = i, .square = static_cast<float>(m_places[i].square * scale * scale)};
        for (size_t channel = 0; channel < 3; ++channel)
        {
            pixel.light[channel] = m_places.ValueAt(m_sensor.values.data() + channel, spot, 3);
            pixel.finished[channel] = m_finished.values[3 * i + channel];
            pixel.finishedWide[channel] = m_finishedWide.values[3 * i + channel];
            ++finishedHistogram[StepOf(pixel.finishedWide[channel])];
        }
        pixels.push_back(pixel);
    }
    if (pixels.size() < m_places.Count() / 2)
    {
        return look;
    }

    // How dark the corners were, what was white, and how bright everything becomes depend on each other. So they take
    // turns.
    Shading shading;
    const auto fromWide = Invert(m_colors.toWide);
    const auto widen = [&](const Pixel& pixel) {
        // What is too bright for one of the colours will be white.
        float white = std::numeric_limits<float>::max();
        for (size_t channel = 0; channel < 3; ++channel)
        {
            white = std::min(white, look.balance[channel] * m_colors.brightest[channel]);
        }
        Color color = pixel.light;
        const auto gain = static_cast<float>(shading.GainAt(pixel.square));
        std::ranges::transform(color, look.balance, color.begin(),
                               [&](float channel, float balance) { return std::min(channel * balance * gain, white); });
        color = Transform(m_colors.toWide, color.data());
        std::ranges::for_each(color, [](float& channel) { channel = std::max(channel, 0.0f); });
        return color;
    };
    constexpr int kRounds = 8;
    for (int round = 0;; ++round)
    {
        std::ranges::fill(histogram, 0u);
        for (const Pixel& pixel : pixels)
        {
            const Color color = widen(pixel);
            std::ranges::for_each(color, [&](float channel) { ++histogram[StepOf(channel)]; });
        }
        look.curve = CurveBetween(histogram, finishedHistogram);
        if (round == kRounds)
        {
            break;
        }
        std::vector<Shading::Sample> samples;
        std::array<std::vector<float>, 3> ratios;
        for (const Pixel& pixel : pixels)
        {
            const float bright = LuminanceOf(pixel.finished.data());
            if (bright < 0.01f || bright > 0.85f)
            {
                continue; // too dark or too bright to tell anything
            }
            const Color color = widen(pixel);
            const float own = LuminanceOf(Transform(toScreen, color.data()).data());
            if (own > 1e-3f)
            {
                const float needed = std::max(BeforeCurve(look.curve, bright), kNothing);
                samples.push_back({pixel.square, std::log(needed / own)});
            }
            // What is nearly grey tells most, but there may be no such thing under a lamp.
            const float mostUneven = m_colors.isBalanced ? 2.0f : 10.0f;
            const auto [least, most] = std::ranges::minmax(pixel.finished);
            if (fromWide && least > most / mostUneven && pixel.index % 3 == 0)
            {
                Color needed{};
                std::ranges::transform(pixel.finishedWide, needed.begin(),
                                       [&](float channel) { return BeforeCurve(look.curve, channel); });
                needed = Transform(*fromWide, needed.data());
                const Color present = Transform(*fromWide, color.data());
                if (std::ranges::min(needed) > kNothing && std::ranges::min(present) > kNothing)
                {
                    for (size_t channel = 0; channel < 3; ++channel)
                    {
                        ratios[channel].push_back(std::log(needed[channel] / present[channel]));
                    }
                }
            }
        }
        constexpr size_t kEnough = 200;
        if (samples.size() >= kEnough)
        {
            shading.Improve(samples);
        }
        if (ratios[1].size() >= kEnough)
        {
            const float green = MedianOf(ratios[1]);
            const float limit = m_colors.isBalanced ? std::exp(0.1f) : 8.0f;
            for (const size_t channel : {size_t{0}, size_t{2}})
            {
                const float change = std::exp((MedianOf(ratios[channel]) - green) * 0.8f);
                look.balance[channel] = std::clamp(look.balance[channel] * change, 1 / limit, limit);
            }
        }
    }
    look.shading = shading.Powers();

    // The curve that comes from comparing place by place is better when everything is where it should be, and the other
    // one when it is not.
    std::vector<std::pair<float, float>> pairs;
    pairs.reserve(2 * pixels.size());
    for (const Pixel& pixel : pixels)
    {
        const Color color = widen(pixel);
        pairs.emplace_back(std::ranges::min(color), std::ranges::min(pixel.finishedWide));
        pairs.emplace_back(std::ranges::max(color), std::ranges::max(pixel.finishedWide));
    }
    const std::array<std::vector<float>, 2> curves = {look.curve, CurveBetween(std::move(pairs))};
    std::vector<Color> developed(m_places.Count(), Color{-1, -1, -1});
    std::vector<Color> target(m_places.Count());
    std::ranges::for_each(pixels, [&](const Pixel& pixel) { target[pixel.index] = pixel.finished; });
    const std::vector<Color> targetParts = Mosaic(target, m_places.Width(), m_places.Height());
    for (const std::vector<float>& curve : curves)
    {
        for (const Pixel& pixel : pixels)
        {
            Color color = widen(pixel);
            ApplyCurve(curve, color);
            color = Transform(toScreen, color.data());
            std::ranges::transform(color, developed[pixel.index].begin(),
                                   [](float channel) { return std::clamp(channel, 0.0f, 1.0f); });
        }
        const Matrix colors = ColorsBetween(Mosaic(developed, m_places.Width(), m_places.Height()), targetParts);
        double difference = 0;
        double count = 0;
        std::array<double, 5> sums{};
        for (const Pixel& pixel : pixels)
        {
            const Color color = Transform(colors, developed[pixel.index].data());
            for (size_t channel = 0; channel < 3; ++channel)
            {
                difference += std::abs(ToScreen(color[channel]) - ToScreen(pixel.finished[channel]));
            }
            const double a = ToScreen(LuminanceOf(color.data()));
            const double b = ToScreen(LuminanceOf(pixel.finished.data()));
            const std::array<double, 5> products = {a, b, a * a, b * b, a * b};
            std::ranges::transform(sums, products, sums.begin(), std::plus());
            ++count;
        }
        difference /= 3 * count;
        if (difference < look.difference)
        {
            look.difference = difference;
            look.curve = curve;
            look.colors = colors;
            const double first = sums[2] - sums[0] * sums[0] / count;
            const double second = sums[3] - sums[1] * sums[1] / count;
            look.likeness =
                first > 1e-9 && second > 1e-9 ? (sums[4] - sums[0] * sums[1] / count) / std::sqrt(first * second) : 0;
        }
    }
    return look;
}

} // namespace

bool CameraLook::ChangesShape() const noexcept
{
    // Nobody sees that a line is bent by less than this part of the picture.
    constexpr double kVisible = 0.003;
    double least = 1;
    double most = 1;
    for (double distance = 0; distance <= 1; distance += 0.125)
    {
        least = std::min(least, ScaleAt(distance));
        most = std::max(most, ScaleAt(distance));
    }
    return most - least > kVisible;
}

double CameraLook::ScaleAt(double distance) const noexcept
{
    return lc::ScaleAt(lens, distance * distance);
}

double CameraLook::GainAt(double distance) const noexcept
{
    const double square = distance * distance;
    return std::exp((shading[0] + shading[1] * square) * square);
}

bool CameraLook::IsConvincing() const noexcept
{
    // In the dark, there is nothing but noise to be compared.
    constexpr double kNear = 0.02;
    constexpr double kFar = 0.08;
    return difference < kFar && (likeness > 0.8 || difference < kNear);
}

Matrix WideToScreen() noexcept
{
    static const Matrix matrix = [] {
        const Matrix adaptation = AdaptWhite(WhiteOf(kWideColors), WhiteOf(kScreenColors));
        const Matrix fromScreen = *ToXyz(kScreenColors);
        return Multiply(*Invert(fromScreen), Multiply(adaptation, *ToXyz(kWideColors)));
    }();
    return matrix;
}

void ApplyCurve(std::span<const float> curve, std::array<float, 3>& color) noexcept
{
    const auto [darkest, brightest] = std::ranges::minmax(color);
    const float low = OnCurve(curve, darkest);
    const float high = OnCurve(curve, brightest);
    const float range = brightest - darkest;
    for (float& channel : color)
    {
        channel = range > 0 ? low + (high - low) * ((channel - darkest) / range) : low;
    }
}

FramePtr Straighten(const AVFrame& photo, const CameraLook& look)
{
    THROW_HR_IF(E_INVALIDARG, photo.format != AV_PIX_FMT_BGR0);
    FramePtr target = AllocateFrame();
    target->format = photo.format;
    target->width = photo.width;
    target->height = photo.height;
    ThrowIfAvFailed(av_frame_copy_props(target.get(), &photo));
    ThrowIfAvFailed(av_frame_get_buffer(target.get(), 0));

    // How much each of four pixels in a row counts for a place between the second and the third. This keeps edges
    // sharp.
    constexpr int kFractions = 256;
    static const std::vector<std::array<float, 4>> weights = [] {
        std::vector<std::array<float, 4>> result(kFractions + 1);
        for (size_t i = 0; i < result.size(); ++i)
        {
            const float t = static_cast<float>(i) / kFractions;
            result[i] = {((2 - t) * t - 1) * t / 2, ((3 * t - 5) * t * t + 2) / 2, ((4 - 3 * t) * t + 1) * t / 2,
                         (t - 1) * t * t / 2};
        }
        return result;
    }();

    const double half = std::hypot(photo.width, photo.height) / 2;
    WorkOnRows(photo.height, [&](int first, int last) noexcept {
        for (int y = first; y < last; ++y)
        {
            uint8_t* pixel = target->data[0] + ptrdiff_t{target->linesize[0]} * y;
            const double down = (y + 0.5 - photo.height / 2.0) / half;
            for (int x = 0; x < photo.width; ++x, pixel += 4)
            {
                const double right = (x + 0.5 - photo.width / 2.0) / half;
                const double scale = ScaleAt(look.lens, right * right + down * down) * half;
                // Outside, there is only the edge.
                const double column = std::clamp(right * scale + photo.width / 2.0 - 0.5, -2.0, photo.width + 1.0);
                const double row = std::clamp(down * scale + photo.height / 2.0 - 0.5, -2.0, photo.height + 1.0);
                const int left = static_cast<int>(std::floor(column));
                const int top = static_cast<int>(std::floor(row));
                const auto& acrossWeights = weights[static_cast<size_t>((column - left) * kFractions + 0.5)];
                const auto& downWeights = weights[static_cast<size_t>((row - top) * kFractions + 0.5)];
                Color sum{};
                for (int i = 0; i < 4; ++i)
                {
                    const uint8_t* line =
                        photo.data[0] + ptrdiff_t{photo.linesize[0]} * std::clamp(top - 1 + i, 0, photo.height - 1);
                    Color part{};
                    for (int j = 0; j < 4; ++j)
                    {
                        const uint8_t* source = line + ptrdiff_t{4} * std::clamp(left - 1 + j, 0, photo.width - 1);
                        for (size_t channel = 0; channel < 3; ++channel)
                        {
                            part[channel] += acrossWeights[static_cast<size_t>(j)] * source[channel];
                        }
                    }
                    for (size_t channel = 0; channel < 3; ++channel)
                    {
                        sum[channel] += downWeights[static_cast<size_t>(i)] * part[channel];
                    }
                }
                std::ranges::transform(sum, pixel, [](float value) {
                    return static_cast<uint8_t>(std::clamp(value + 0.5f, 0.0f, 255.0f));
                });
                pixel[3] = 255;
            }
        }
    });
    return target;
}

CameraLook FindLook(const LightPicture& sensor, const SensorColors& colors, const LightPicture& finished)
{
    CameraLook best;
    constexpr int kSmallest = 8;
    if (std::min({sensor.width, sensor.height, finished.width, finished.height}) < kSmallest)
    {
        return best;
    }
    const auto [sensorRows, finishedRows] = CommonRows(sensor, finished);
    const double shape = static_cast<double>(finished.width) / finishedRows.count;
    const int width = std::max(kSmallest, static_cast<int>(std::lround(kLongerSide * std::min(shape, 1.0))));
    const int height = std::max(kSmallest, static_cast<int>(std::lround(kLongerSide / std::max(shape, 1.0))));
    const LightPicture seen = Resize(sensor, sensorRows, width, height);
    const LightPicture wanted = Resize(finished, finishedRows, width, height);
    const auto compare = [&](const SensorColors& known) {
        const Comparison comparison(seen, wanted, known);
        const std::vector<std::array<double, 3>> lenses = comparison.FindLenses();
        std::vector<CameraLook> looks(lenses.size());
        WorkOnParts(static_cast<int>(looks.size()), [&](int part) noexcept {
            try
            {
                looks[static_cast<size_t>(part)] = comparison.LookThrough(lenses[static_cast<size_t>(part)]);
            }
            CATCH_LOG(); // then it does not convince anybody
        });
        return *std::ranges::min_element(looks, {}, &CameraLook::difference);
    };
    best = compare(colors);
    constexpr double kDoubtful = 0.025;
    if (colors.isBalanced && best.difference > kDoubtful)
    {
        // The camera may have taken something else for white than what it says.
        SensorColors unbalanced = colors;
        unbalanced.isBalanced = false;
        const CameraLook other = compare(unbalanced);
        if (other.difference < best.difference)
        {
            best = other;
        }
    }

    // The places so far were those of the part that both show.
    const double ratio = std::hypot(sensor.width, sensor.height) / std::hypot(sensor.width, sensorRows.count);
    best.lens[1] *= std::pow(ratio, 2);
    best.lens[2] *= std::pow(ratio, 4);
    best.shading[0] *= std::pow(ratio, 2);
    best.shading[1] *= std::pow(ratio, 4);
    return best;
}

} // namespace lc
