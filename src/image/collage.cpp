#include "pch.h"

#include "image/collage.h"

#include <algorithm>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using Color = std::array<float, 4>; // blue, green, red and the opacity, with which the others are multiplied

Color ColorAt(const Picture& picture, int x, int y) noexcept
{
    if (x < 0 || y < 0 || x >= picture.width || y >= picture.height)
    {
        return {};
    }
    const uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * picture.width + x)];
    const float opacity = picture.hasAlpha ? static_cast<float>(pixel[3]) / 255 : 1;
    return {opacity * static_cast<float>(pixel[0]), opacity * static_cast<float>(pixel[1]),
            opacity * static_cast<float>(pixel[2]), opacity};
}

void AddTo(Color& sum, const Color& color, float share) noexcept
{
    for (size_t channel = 0; channel < sum.size(); ++channel)
    {
        sum[channel] += share * color[channel];
    }
}

// Between the middles of four pixels
Color ColorBetween(const Picture& picture, float x, float y) noexcept
{
    const float left = std::floor(x - 0.5f);
    const float top = std::floor(y - 0.5f);
    const float right = x - 0.5f - left;
    const float down = y - 0.5f - top;
    const int column = static_cast<int>(left);
    const int row = static_cast<int>(top);
    Color sum{};
    AddTo(sum, ColorAt(picture, column, row), (1 - right) * (1 - down));
    AddTo(sum, ColorAt(picture, column + 1, row), right * (1 - down));
    AddTo(sum, ColorAt(picture, column, row + 1), (1 - right) * down);
    AddTo(sum, ColorAt(picture, column + 1, row + 1), right * down);
    return sum;
}

void Store(const Color& color, uint8_t* pixel) noexcept
{
    for (size_t channel = 0; channel < 3; ++channel)
    {
        const float value = color[3] > 0 ? color[channel] / color[3] : 0;
        pixel[channel] = static_cast<uint8_t>(std::clamp(value, 0.0f, 255.0f) + 0.5f);
    }
    pixel[3] = static_cast<uint8_t>(std::clamp(color[3], 0.0f, 1.0f) * 255 + 0.5f);
}

} // namespace

Collage::Collage(int width, int height) : m_picture{.width = width, .height = height, .hasAlpha = true}
{
    constexpr int kLargest = 4096;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, width <= 0 || height <= 0 || width > kLargest || height > kLargest);
    m_picture.pixels.resize(size_t{4} * width * height);
}

void Collage::Cover(size_t pixel, const Color& color) noexcept
{
    uint8_t* const known = &m_picture.pixels[4 * pixel];
    const float opacity = static_cast<float>(known[3]) / 255;
    Color mixed = color;
    AddTo(mixed,
          {opacity * static_cast<float>(known[0]), opacity * static_cast<float>(known[1]),
           opacity * static_cast<float>(known[2]), opacity},
          1 - color[3]);
    Store(mixed, known);
}

void Collage::Fill(uint32_t color) noexcept
{
    const float opacity = static_cast<float>(color >> 24) / 255;
    const Color whole = {opacity * static_cast<float>(color & 255), opacity * static_cast<float>(color >> 8 & 255),
                         opacity * static_cast<float>(color >> 16 & 255), opacity};
    for (size_t i = 0; i < m_picture.pixels.size() / 4; ++i)
    {
        Cover(i, whole);
    }
}

void Collage::Add(const Picture& picture, const Placement& placement, float opacity)
{
    const auto& [xx, xy, yx, yy, left, top] = placement;
    const float area = xx * yy - xy * yx;
    constexpr float kFar = 1e6f;
    const bool isPlausible = std::ranges::all_of(std::array{xx, xy, yx, yy, left, top},
                                                 [](float number) { return std::abs(number) < kFar; });
    if (!isPlausible || !(std::abs(area) > 1e-9f) || picture.pixels.empty())
    {
        return;
    }
    // Only what is around its corners has to be looked at.
    std::array<float, 4> box = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (int corner = 0; corner < 4; ++corner)
    {
        const float x = corner % 2 == 0 ? 0.0f : static_cast<float>(picture.width);
        const float y = corner < 2 ? 0.0f : static_cast<float>(picture.height);
        const float toX = xx * x + xy * y + left;
        const float toY = yx * x + yy * y + top;
        box = {std::min(box[0], toX), std::min(box[1], toY), std::max(box[2], toX), std::max(box[3], toY)};
    }
    const auto inside = [](float place, int length) {
        return static_cast<int>(std::clamp(place, 0.0f, static_cast<float>(length)));
    };
    const int lastX = inside(std::ceil(box[2]), m_picture.width);
    const int lastY = inside(std::ceil(box[3]), m_picture.height);
    // If it becomes smaller, every pixel is the middle of several places.
    const int parts = std::clamp(static_cast<int>(std::ceil(1 / std::sqrt(std::abs(area)))), 1, 8);
    for (int row = inside(std::floor(box[1]), m_picture.height); row < lastY; ++row)
    {
        for (int column = inside(std::floor(box[0]), m_picture.width); column < lastX; ++column)
        {
            Color sum{};
            for (int part = 0; part < parts * parts; ++part)
            {
                const auto at = [&](int index) {
                    return (static_cast<float>(index) + 0.5f) / static_cast<float>(parts);
                };
                const float x = static_cast<float>(column) + at(part % parts) - left;
                const float y = static_cast<float>(row) + at(part / parts) - top;
                AddTo(sum, ColorBetween(picture, (yy * x - xy * y) / area, (xx * y - yx * x) / area),
                      opacity / static_cast<float>(parts * parts));
            }
            if (sum[3] > 0)
            {
                Cover(size_t{1} * row * m_picture.width + column, sum);
            }
        }
    }
}

void Collage::Add(const Picture& picture)
{
    Add(picture, {.xx = static_cast<float>(m_picture.width) / static_cast<float>(std::max(picture.width, 1)),
                  .yy = static_cast<float>(m_picture.height) / static_cast<float>(std::max(picture.height, 1))});
}

std::unique_ptr<Collage> ShowTogether(const std::vector<Picture>& pictures, size_t most, uint32_t paper)
{
    constexpr int kSide = 512;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, pictures.empty());
    const int count = static_cast<int>(std::min(pictures.size(), most));
    const int inRow = static_cast<int>(std::ceil(std::sqrt(static_cast<float>(count))));
    const int gap = inRow > 1 ? kSide / inRow / 20 : 0;
    const int cell = (kSide - (inRow - 1) * gap) / inRow;
    const int rows = (count + inRow - 1) / inRow;
    auto collage = count == 1 ? std::make_unique<Collage>(pictures[0].width, pictures[0].height)
                              : std::make_unique<Collage>(kSide, rows * (cell + gap) - gap);
    collage->Fill(paper);
    if (count == 1)
    {
        collage->Add(pictures[0]);
        return collage;
    }
    for (int i = 0; i < count; ++i)
    {
        const Picture& picture = pictures[static_cast<size_t>(i)];
        const float scale = static_cast<float>(cell) / static_cast<float>(std::max({picture.width, picture.height, 1}));
        const auto middleOf = [&](int index, int length) {
            return static_cast<float>(index * (cell + gap)) +
                   (static_cast<float>(cell) - scale * static_cast<float>(length)) / 2;
        };
        collage->Add(picture, {.xx = scale,
                               .yy = scale,
                               .left = middleOf(i % inRow, picture.width),
                               .top = middleOf(i / inRow, picture.height)});
    }
    return collage;
}

void Collage::Round(float radius) noexcept
{
    const auto width = static_cast<float>(m_picture.width);
    const auto height = static_cast<float>(m_picture.height);
    const float length = radius * width;
    for (int y = 0; y < m_picture.height; ++y)
    {
        for (int x = 0; x < m_picture.width; ++x)
        {
            // How far it is from the middle of the circle in this corner
            const float outsideX =
                std::max(length - std::min(static_cast<float>(x) + 0.5f, width - static_cast<float>(x) - 0.5f), 0.0f);
            const float outsideY =
                std::max(length - std::min(static_cast<float>(y) + 0.5f, height - static_cast<float>(y) - 0.5f), 0.0f);
            const float share = std::clamp(length - std::hypot(outsideX, outsideY) + 0.5f, 0.0f, 1.0f);
            uint8_t& opacity = m_picture.pixels[size_t{4} * (size_t{1} * y * m_picture.width + x) + 3];
            opacity = static_cast<uint8_t>(static_cast<float>(opacity) * share + 0.5f);
        }
    }
}

Picture Collage::Decode(int maxSize)
{
    const int longer = std::max(m_picture.width, m_picture.height);
    if (maxSize <= 0 || maxSize >= longer)
    {
        return m_picture;
    }
    Picture smaller{.width = std::max(m_picture.width * maxSize / longer, 1),
                    .height = std::max(m_picture.height * maxSize / longer, 1),
                    .hasAlpha = true};
    smaller.pixels.resize(size_t{4} * smaller.width * smaller.height);
    const float stepX = static_cast<float>(m_picture.width) / static_cast<float>(smaller.width);
    const float stepY = static_cast<float>(m_picture.height) / static_cast<float>(smaller.height);
    for (int row = 0; row < smaller.height; ++row)
    {
        for (int column = 0; column < smaller.width; ++column)
        {
            // Everything that this pixel covers, also parts of others
            const float left = static_cast<float>(column) * stepX;
            const float top = static_cast<float>(row) * stepY;
            Color sum{};
            for (int y = static_cast<int>(top); static_cast<float>(y) < top + stepY; ++y)
            {
                const float high =
                    std::min(static_cast<float>(y) + 1, top + stepY) - std::max(static_cast<float>(y), top);
                for (int x = static_cast<int>(left); static_cast<float>(x) < left + stepX; ++x)
                {
                    const float wide =
                        std::min(static_cast<float>(x) + 1, left + stepX) - std::max(static_cast<float>(x), left);
                    AddTo(sum, ColorAt(m_picture, x, y), high * wide / (stepX * stepY));
                }
            }
            Store(sum, &smaller.pixels[size_t{4} * (size_t{1} * row * smaller.width + column)]);
        }
    }
    return smaller;
}

} // namespace lc
