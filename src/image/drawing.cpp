#include "pch.h"

#include "image/drawing.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include <wincodec.h>

namespace lc
{
namespace
{

using Color = Drawing::Color;
using Place = Drawing::Place;

constexpr int kSize = 1024;

void Blend(Picture& picture, int x, int y, const Color& color, double share) noexcept
{
    uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
    for (size_t channel = 0; channel < 3; ++channel)
    {
        uint8_t& target = pixel[2 - channel];
        target = static_cast<uint8_t>(target + (color[channel] - target) * std::clamp(share, 0.0, 1.0) + 0.5);
    }
}

// Goes along the longer side. How much of a pixel is covered says how dark it becomes.
void DrawLine(Picture& picture, Place from, Place to, double width, const Color& color) noexcept
{
    const bool isSteep = std::abs(to.y - from.y) > std::abs(to.x - from.x);
    if (isSteep)
    {
        std::swap(from.x, from.y);
        std::swap(to.x, to.y);
    }
    if (from.x > to.x)
    {
        std::swap(from, to);
    }
    // A dot also is something.
    const double missing = std::max(1 - (to.x - from.x), 0.0) / 2;
    const double slope = to.x > from.x ? (to.y - from.y) / (to.x - from.x) : 0;
    const double begin = from.x - missing;
    const double end = to.x + missing;
    const double half = width / 2 * std::sqrt(1 + slope * slope);
    const int length = isSteep ? picture.height : picture.width;
    const int other = isSteep ? picture.width : picture.height;
    const int last = static_cast<int>(std::min(std::floor(end), length - 1.0));
    for (int x = static_cast<int>(std::max(std::floor(begin), 0.0)); x <= last; ++x)
    {
        const double inside = std::min(end, x + 1.0) - std::max(begin, static_cast<double>(x));
        const double middle = from.y + (std::clamp(x + 0.5, begin, end) - from.x) * slope;
        const int lowest = static_cast<int>(std::clamp(std::ceil(middle + half), 0.0, other - 1.0));
        for (int y = static_cast<int>(std::clamp(std::floor(middle - half), 0.0, other * 1.0)); y <= lowest; ++y)
        {
            const double covered = std::min(y + 1.0, middle + half) - std::max<double>(y, middle - half);
            if (covered > 0)
            {
                Blend(picture, isSteep ? y : x, isSteep ? x : y, color, inside * covered);
            }
        }
    }
}

// What is inside of an odd number of lines
void FillArea(Picture& picture, const std::vector<Place>& places, const std::vector<size_t>& ends, const Color& color,
              double opacity)
{
    constexpr int kFiner = 3; // rows in a pixel
    std::vector<double> crossings;
    std::vector<double> shares(static_cast<size_t>(picture.width)); // of the pixels in a row
    const auto [top, bottom] = std::ranges::minmax(places, {}, &Place::y);
    const int first = static_cast<int>(std::clamp(top.y, 0.0, picture.height * 1.0)) * kFiner;
    const int last = static_cast<int>(std::clamp(bottom.y + 1, 0.0, picture.height * 1.0)) * kFiner;
    for (int row = first; row < last; ++row)
    {
        const double y = (row + 0.5) / kFiner;
        crossings.clear();
        for (size_t i = 0, begin = 0, path = 0; i < places.size(); ++i)
        {
            const size_t end = path < ends.size() ? ends[path] : places.size();
            if (i >= end)
            {
                begin = i;
                ++path;
            }
            const size_t stop = path < ends.size() ? ends[path] : places.size();
            const Place& from = places[i];
            const Place& to = places[i + 1 < stop ? i + 1 : begin];
            if ((from.y <= y) != (to.y <= y))
            {
                crossings.push_back(from.x + (y - from.y) * (to.x - from.x) / (to.y - from.y));
            }
        }
        std::ranges::sort(crossings);
        for (size_t i = 1; i < crossings.size(); i += 2)
        {
            const double left = std::clamp(crossings[i - 1], 0.0, picture.width * 1.0);
            const double right = std::clamp(crossings[i], 0.0, picture.width * 1.0);
            for (int x = static_cast<int>(left); x < right && x < picture.width; ++x)
            {
                shares[x] += (std::min(x + 1.0, right) - std::max<double>(x, left)) / kFiner;
            }
        }
        for (int x = 0; x < picture.width && row % kFiner == kFiner - 1; ++x)
        {
            if (shares[x] > 0)
            {
                Blend(picture, x, row / kFiner, color, std::min(shares[x], 1.0) * opacity);
                shares[x] = 0;
            }
        }
    }
}

Color Lit(const Color& color, double light) noexcept
{
    Color lit{};
    std::ranges::transform(color, lit.begin(), [&](uint8_t channel) {
        return static_cast<uint8_t>(std::clamp(channel * light, 0.0, 255.0) + 0.5);
    });
    return lit;
}

// How much a thread shines depends on where it goes. That is what makes the parts of an embroidery look different,
// even if all of them have the same colour.
void DrawThread(Picture& picture, const Place& from, const Place& to, double width, const Color& color) noexcept
{
    constexpr double kLamp = 0.6; // the direction in which it shines the most
    constexpr double kEdge = 0.62;
    constexpr double kMiddle = 0.5; // of the width
    const double shine = std::abs(std::cos(std::atan2(to.y - from.y, to.x - from.x) - kLamp));
    const double light = 0.8 + 0.25 * shine;
    if (width < 2)
    {
        DrawLine(picture, from, to, width, Lit(color, 0.95 * light));
        return;
    }
    DrawLine(picture, from, to, width, Lit(color, kEdge * light));
    DrawLine(picture, from, to, kMiddle * width, Lit(color, 1.1 * light));
}

// A damaged file can say that something is infinitely far away, or at no place at all. Nobody could calculate with
// that, so it is left out.
void KeepRealPlaces(Drawing::Stroke& stroke) noexcept
{
    constexpr double kFarthest = 1e15;
    const auto isReal = [](double number) { return std::abs(number) < kFarthest; };
    size_t kept = 0;
    auto end = stroke.ends.begin();
    for (size_t i = 0; i < stroke.places.size(); ++i)
    {
        for (; end != stroke.ends.end() && *end <= i; ++end)
        {
            *end = kept;
        }
        const Place place = stroke.places[i];
        if (isReal(place.x) && isReal(place.y))
        {
            stroke.places[kept++] = place;
        }
    }
    std::fill(end, stroke.ends.end(), kept);
    stroke.places.resize(kept);
    stroke.width = isReal(stroke.width) ? stroke.width : 0;
}

} // namespace

DrawingReader::DrawingReader(Drawing drawing) : m_drawing(std::move(drawing))
{
    std::ranges::for_each(m_drawing.strokes, KeepRealPlaces);
    std::erase_if(m_drawing.strokes, [](const Drawing::Stroke& stroke) { return stroke.places.empty(); });
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_drawing.strokes.empty());
    FindEdges();
    const double longer = std::max({m_most.x - m_least.x, m_most.y - m_least.y, 1e-12});
    m_width = static_cast<int>(kSize * std::max((m_most.x - m_least.x) / longer, m_drawing.narrowest));
    m_height = static_cast<int>(kSize * std::max((m_most.y - m_least.y) / longer, m_drawing.narrowest));
}

Picture DrawingReader::Decode(int maxSize)
{
    const double share = maxSize > 0 && maxSize < kSize ? static_cast<double>(maxSize) / kSize : 1;
    Picture picture{
        .width = std::max(1, static_cast<int>(std::lround(m_width * share))),
        .height = std::max(1, static_cast<int>(std::lround(m_height * share))),
    };
    picture.pixels.resize(size_t{4} * picture.width * picture.height);
    for (size_t i = 0; i < picture.pixels.size(); i += 4)
    {
        const auto [red, green, blue] = m_drawing.paper;
        const std::array<uint8_t, 4> pixel = {blue, green, red, 255};
        std::ranges::copy(pixel, picture.pixels.begin() + static_cast<ptrdiff_t>(i));
    }
    constexpr double kFilled = 0.92;
    const double wide = std::max(m_most.x - m_least.x, 1e-12);
    const double high = std::max(m_most.y - m_least.y, 1e-12);
    const double scale = kFilled * std::min(picture.width / wide, picture.height / high);
    const auto toPixel = [&](const Place& place) {
        constexpr double kFar = 1e6;
        const double x = picture.width / 2.0 + (place.x - (m_least.x + m_most.x) / 2) * scale;
        const double y = picture.height / 2.0 - (place.y - (m_least.y + m_most.y) / 2) * scale;
        return Place{std::clamp(x, -kFar, kFar), std::clamp(y, -kFar, kFar)};
    };
    const double thinnest = std::max(1.0, std::max(picture.width, picture.height) / 500.0);
    const auto draw = [&](const Drawing::Stroke& stroke) {
        std::vector<Place> places(stroke.places.size());
        std::ranges::transform(stroke.places, places.begin(), toPixel);
        if (stroke.isArea)
        {
            FillArea(picture, places, stroke.ends, stroke.color, stroke.opacity);
            return;
        }
        const double width = std::max(stroke.width * scale, m_drawing.isToScale ? 0 : thinnest);
        for (size_t i = 1; i < places.size(); ++i)
        {
            m_drawing.pen == Drawing::Pen::Thread ? DrawThread(picture, places[i - 1], places[i], width, stroke.color)
                                                  : DrawLine(picture, places[i - 1], places[i], width, stroke.color);
        }
    };
    if (m_drawing.isInOrder)
    {
        std::ranges::for_each(m_drawing.strokes, draw);
        return picture;
    }
    // Areas would hide the lines.
    for (const bool isArea : {true, false})
    {
        for (const Drawing::Stroke& stroke : m_drawing.strokes)
        {
            if (stroke.isArea == isArea)
            {
                draw(stroke);
            }
        }
    }
    return picture;
}

// The box around everything, unless a few things are so far away that nothing of the others would be seen.
void DrawingReader::FindEdges()
{
    std::array<std::vector<double>, 4> sides;
    for (const Drawing::Stroke& stroke : m_drawing.strokes)
    {
        const auto [left, right] = std::ranges::minmax(stroke.places, {}, &Place::x);
        const auto [low, high] = std::ranges::minmax(stroke.places, {}, &Place::y);
        sides[0].push_back(left.x);
        sides[1].push_back(right.x);
        sides[2].push_back(low.y);
        sides[3].push_back(high.y);
    }
    std::array<double, 4> all{};
    std::array<double, 4> most{};
    for (size_t i = 0; i < sides.size(); ++i)
    {
        std::ranges::sort(sides[i]);
        const size_t few = sides[i].size() / 50;
        const bool isLeast = i % 2 == 0;
        all[i] = isLeast ? sides[i].front() : sides[i].back();
        most[i] = isLeast ? sides[i][few] : sides[i][sides[i].size() - 1 - few];
    }
    constexpr double kFar = 15;
    const double usual = std::max(most[1] - most[0], most[3] - most[2]);
    for (size_t i = 0; i < 4 && usual > 0; i += 2)
    {
        if (all[i + 1] - all[i] > kFar * usual)
        {
            all[i] = most[i] - 0.05 * usual;
            all[i + 1] = most[i + 1] + 0.05 * usual;
        }
    }
    m_least = {all[0], all[2]};
    m_most = {all[1], all[3]};
}

} // namespace lc
