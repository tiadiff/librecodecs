#include "pch.h"

#include "image/splat_reader.h"
#include "image/model_reader.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include <wincodec.h>

namespace lc
{
namespace
{

using Point = std::array<float, 3>;

float Dot(const Point& a, const Point& b) noexcept
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// The three axes of somebody who looks at it: to the right, up, and towards him.
std::array<Point, 3> FindAxes(bool isUpright) noexcept
{
    const Point towards = ModelReader::TowardsViewer(); // if the third axis goes up
    const float length = std::hypot(towards[0], towards[1]);
    const Point right = {-towards[1] / length, towards[0] / length, 0};
    const Point up = {-towards[2] * towards[0] / length, -towards[2] * towards[1] / length, length};
    std::array<Point, 3> axes = {right, up, towards};
    for (Point& axis : axes)
    {
        // The front looks along the third axis when the second one goes up, and against it otherwise.
        axis = isUpright ? Point{axis[0], axis[2], -axis[1]} : Point{axis[0], -axis[2], axis[1]};
    }
    return axes;
}

// How far a splat goes along each of its own axes, in the world
std::array<Point, 3> FindExtent(const Splats::Splat& splat) noexcept
{
    const float x = static_cast<float>(splat.turn[0]) / 127;
    const float y = static_cast<float>(splat.turn[1]) / 127;
    const float z = static_cast<float>(splat.turn[2]) / 127;
    const float w = static_cast<float>(splat.turn[3]) / 127;
    std::array<Point, 3> axes = {{
        {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)},
        {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
        {2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)},
    }};
    for (size_t i = 0; i < 3; ++i)
    {
        std::ranges::for_each(axes[i], [&](float& part) { part *= splat.size[i]; });
    }
    return axes;
}

// What is at the place of a sorted list where this share of it is below. If there are only a few, it is farther out.
float AtShare(std::vector<float>& numbers, float share)
{
    const float exact = share * static_cast<float>(numbers.size() - 1);
    const auto place = static_cast<ptrdiff_t>(share > 0.5f ? std::ceil(exact) : exact);
    std::ranges::nth_element(numbers, numbers.begin() + place);
    return numbers[static_cast<size_t>(place)];
}

} // namespace

SplatReader::SplatReader(Splats scan) : m_scan(std::move(scan))
{
    // What nobody sees is only in the way.
    constexpr uint8_t kNothing = 4;
    constexpr float kFar = 1e9f;
    std::erase_if(m_scan.splats, [](const Splats::Splat& splat) {
        const auto isPlausible = [](float number) { return std::abs(number) < kFar; };
        return splat.color[3] < kNothing || !std::ranges::all_of(splat.place, isPlausible) ||
               !std::ranges::all_of(splat.size, isPlausible);
    });
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_scan.splats.empty());
    FindMiddle();
}

// Around what somebody has scanned, there is often a whole street that nobody wants to see. It has few splats, and they
// are far away.
void SplatReader::FindMiddle()
{
    constexpr size_t kEnough = 200'000;
    const size_t step = 1 + m_scan.splats.size() / kEnough;
    std::array<std::vector<float>, 3> places;
    for (size_t i = 0; i < m_scan.splats.size(); i += step)
    {
        for (size_t axis = 0; axis < 3; ++axis)
        {
            places[axis].push_back(m_scan.splats[i].place[axis]);
        }
    }
    for (size_t axis = 0; axis < 3; ++axis)
    {
        m_middle[axis] = (AtShare(places[axis], 0.1f) + AtShare(places[axis], 0.9f)) / 2;
    }
    std::vector<float> distances;
    for (size_t i = 0; i < m_scan.splats.size(); i += step)
    {
        const Point& place = m_scan.splats[i].place;
        const Point way = {place[0] - m_middle[0], place[1] - m_middle[1], place[2] - m_middle[2]};
        distances.push_back(std::sqrt(Dot(way, way)));
    }
    constexpr float kAlmostAll = 0.995f;
    constexpr float kOutside = 2.5f;
    m_radius = std::min(AtShare(distances, kAlmostAll) * 1.05f, AtShare(distances, 0.5f) * kOutside);
}

// How it looks from one side. The last number of a pixel is how much of it is not covered.
class SplatReader::Canvas
{
public:
    using Pixel = std::array<float, 4>;

    // Shows what is in the box, whose sides are at the left, above, at the right and below.
    Canvas(int size, const std::array<float, 4>& box)
        : m_size(size), m_pixels(size_t{1} * size * size, Pixel{0, 0, 0, 1})
    {
        m_scale = static_cast<float>(size) / std::max({box[2] - box[0], box[3] - box[1], 1e-12f});
        m_left = static_cast<float>(size) / 2 - (box[0] + box[2]) / 2 * m_scale;
        m_top = static_cast<float>(size) / 2 - (box[1] + box[3]) / 2 * m_scale;
    }

    std::span<const Pixel> Pixels() const noexcept { return m_pixels; }

    // What is in front of the others comes first.
    void Draw(const Splats::Splat& splat, const std::array<float, 2>& place, const std::array<Point, 3>& axes) noexcept
    {
        // It is an ellipse.
        float xx = 0;
        float xy = 0;
        float yy = 0;
        for (const Point& extent : FindExtent(splat))
        {
            const float x = Dot(axes[0], extent) * m_scale;
            const float y = -Dot(axes[1], extent) * m_scale;
            xx += x * x;
            xy += x * y;
            yy += y * y;
        }
        // A pixel shows what is around its middle. What is much smaller becomes fainter instead.
        constexpr float kPixel = 0.3f;
        const float area = std::max(xx * yy - xy * xy, 0.0f);
        xx += kPixel;
        yy += kPixel;
        const float larger = xx * yy - xy * xy;
        const float opacity = static_cast<float>(splat.color[3]) / 255 * std::sqrt(area / larger);
        constexpr float kReach = 3;
        const float x = place[0] * m_scale + m_left;
        const float y = place[1] * m_scale + m_top;
        const float reachX = kReach * std::sqrt(xx);
        const float reachY = kReach * std::sqrt(yy);
        const auto last = static_cast<float>(m_size - 1);
        if (!(x + reachX >= 0 && x - reachX <= last && y + reachY >= 0 && y - reachY <= last))
        {
            return;
        }
        const int lastX = static_cast<int>(std::min(x + reachX, last));
        const int lastY = static_cast<int>(std::min(y + reachY, last));
        for (int row = static_cast<int>(std::max(y - reachY, 0.0f)); row <= lastY; ++row)
        {
            for (int column = static_cast<int>(std::max(x - reachX, 0.0f)); column <= lastX; ++column)
            {
                Pixel& pixel = m_pixels[size_t{1} * row * m_size + column];
                constexpr float kLittle = 0.004f;
                if (pixel[3] < kLittle)
                {
                    continue; // Nothing behind it can be seen.
                }
                const float awayX = static_cast<float>(column) + 0.5f - x;
                const float awayY = static_cast<float>(row) + 0.5f - y;
                const float distance = (yy * awayX * awayX - 2 * xy * awayX * awayY + xx * awayY * awayY) / larger;
                if (distance < kReach * kReach)
                {
                    const float share = opacity * std::exp(-distance / 2) * pixel[3];
                    for (size_t channel = 0; channel < 3; ++channel)
                    {
                        pixel[channel] += share * static_cast<float>(splat.color[channel]);
                    }
                    pixel[3] -= share;
                }
            }
        }
    }

    // The box around nearly everything that can be seen well
    std::array<float, 4> FindBox() const
    {
        std::array<std::vector<float>, 2> sums = {std::vector<float>(m_size), std::vector<float>(m_size)};
        float all = 0;
        for (int i = 0; i < m_size * m_size; ++i)
        {
            constexpr float kFaint = 0.3f;
            const float covered = 1 - m_pixels[i][3];
            const float counted = covered > kFaint ? covered : 0;
            sums[0][i % m_size] += counted;
            sums[1][i / m_size] += counted;
            all += counted;
        }
        std::array<float, 4> box{};
        const std::array<float, 2> begins = {m_left, m_top};
        for (size_t i = 0; i < 2; ++i)
        {
            const float outside = all / 250;
            int first = 0;
            int last = m_size - 1;
            for (float sum = sums[i][0]; sum <= outside && first < last; sum += sums[i][first])
            {
                ++first;
            }
            for (float sum = sums[i][last]; sum <= outside && last > first; sum += sums[i][last])
            {
                --last;
            }
            box[i] = (static_cast<float>(first) - begins[i]) / m_scale;
            box[2 + i] = (static_cast<float>(last + 1) - begins[i]) / m_scale;
        }
        return box;
    }

private:
    int m_size = 0;
    float m_scale = 1;
    float m_left = 0;
    float m_top = 0;
    std::vector<Pixel> m_pixels;
};

Picture SplatReader::Decode(int maxSize)
{
    const int size = maxSize > 0 && maxSize < kSize ? maxSize : kSize;
    const std::array<Point, 3> axes = FindAxes(m_scan.isUpright);
    struct Item
    {
        uint32_t index = 0;
        float depth = 0;
        std::array<float, 2> place{};
    };
    std::vector<Item> items;
    std::array<float, 4> box = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (size_t i = 0; i < m_scan.splats.size(); ++i)
    {
        const Splats::Splat& splat = m_scan.splats[i];
        const Point way = {splat.place[0] - m_middle[0], splat.place[1] - m_middle[1], splat.place[2] - m_middle[2]};
        const float largest = std::ranges::max(splat.size);
        if (Dot(way, way) > m_radius * m_radius || largest > m_radius)
        {
            continue;
        }
        const Item item{static_cast<uint32_t>(i), Dot(axes[2], way), {Dot(axes[0], way), -Dot(axes[1], way)}};
        items.push_back(item);
        for (size_t j = 0; j < 2; ++j)
        {
            box[j] = std::min(box[j], item.place[j] - largest);
            box[2 + j] = std::max(box[2 + j], item.place[j] + largest);
        }
    }
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, items.empty());
    std::ranges::sort(items, std::greater<>(), &Item::depth); // The closest one first

    const auto draw = [&](int pixels, const std::array<float, 4>& inside) {
        Canvas canvas(pixels, inside);
        for (const Item& item : items)
        {
            canvas.Draw(m_scan.splats[item.index], item.place, axes);
        }
        return canvas;
    };
    // First a small one, which tells where there is something.
    constexpr int kPreview = 128;
    constexpr float kMargin = 0.03f;
    box = draw(kPreview, box).FindBox();
    const float margin = kMargin * std::max(box[2] - box[0], box[3] - box[1]);
    const Canvas canvas = draw(size, {box[0] - margin, box[1] - margin, box[2] + margin, box[3] + margin});

    Picture picture{.width = size, .height = size, .hasAlpha = true};
    picture.pixels.resize(canvas.Pixels().size() * 4);
    for (size_t i = 0; i < canvas.Pixels().size(); ++i)
    {
        const Canvas::Pixel& pixel = canvas.Pixels()[i];
        const float covered = 1 - pixel[3];
        for (size_t channel = 0; channel < 3; ++channel)
        {
            const float color = covered > 0 ? pixel[2 - channel] / covered : 0;
            picture.pixels[4 * i + channel] = static_cast<uint8_t>(std::clamp(color, 0.0f, 255.0f) + 0.5f);
        }
        picture.pixels[4 * i + 3] = static_cast<uint8_t>(std::clamp(covered, 0.0f, 1.0f) * 255 + 0.5f);
    }
    return picture;
}

} // namespace lc
