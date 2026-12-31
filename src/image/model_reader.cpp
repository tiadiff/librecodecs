#include "pch.h"

#include "image/model_reader.h"

#include <algorithm>
#include <cmath>

#include <wincodec.h>

namespace lc
{
namespace
{

using Point = Model::Point;
using Color = Model::Color;
using Corners = std::array<Point, 3>;

Point Subtract(const Point& a, const Point& b) noexcept
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

float Dot(const Point& a, const Point& b) noexcept
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Point Cross(const Point& a, const Point& b) noexcept
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

// The box around everything
struct Box
{
    Point least = {INFINITY, INFINITY, INFINITY};
    Point most = {-INFINITY, -INFINITY, -INFINITY};

    void Include(const Point& point) noexcept
    {
        for (size_t axis = 0; axis < 3; ++axis)
        {
            least[axis] = std::min(least[axis], point[axis]);
            most[axis] = std::max(most[axis], point[axis]);
        }
    }
    float Length(size_t axis) const noexcept { return most[axis] - least[axis]; }
    float Middle(size_t axis) const noexcept { return (least[axis] + most[axis]) / 2; }
};

// How much of the ground below the model it would touch if this axis went up.
float StandsOn(const Model& model, const Box& box, size_t up) noexcept
{
    constexpr float kTolerance = 0.03f; // Scanners are not exact.
    const float ground = box.least[up] + kTolerance * box.Length(up);
    float area = 0;
    for (const auto& [corners, color] : model.triangles)
    {
        if (corners[0][up] <= ground && corners[1][up] <= ground && corners[2][up] <= ground)
        {
            const Point sides = Cross(Subtract(corners[1], corners[0]), Subtract(corners[2], corners[0]));
            area += std::abs(sides[up]) / 2;
        }
    }
    return area / std::max(box.Length((up + 1) % 3) * box.Length((up + 2) % 3), 1e-30f);
}

// What only stands on something flat when it is turned probably has to be turned.
size_t FindUp(const Model& model, const Box& box) noexcept
{
    constexpr float kNothing = 0.02f;
    constexpr float kEnough = 0.15f;
    if (model.up == Model::Up::Third)
    {
        return 2;
    }
    if (model.up == Model::Up::Second)
    {
        return 1;
    }
    const size_t usual = model.up == Model::Up::MaybeThird ? 2 : 1;
    const size_t other = 3 - usual;
    return StandsOn(model, box, usual) < kNothing && StandsOn(model, box, other) > kEnough ? other : usual;
}

// Turns everything for somebody who stands in front of it, a bit to the right, and looks down at it: to the right, up,
// and towards him.
class View
{
public:
    explicit View(size_t up) noexcept
    {
        constexpr float kAround = -0.6f; // in radians
        constexpr float kAbove = 0.5f;
        const float sinAround = std::sin(kAround);
        const float cosAround = std::cos(kAround);
        const float sinAbove = std::sin(kAbove);
        const float cosAbove = std::cos(kAbove);
        m_axes = {{
            {cosAround, -sinAround, 0},
            {sinAround * sinAbove, cosAround * sinAbove, cosAbove},
            {-cosAbove * sinAround, -cosAbove * cosAround, sinAbove},
        }};
        if (up == 1)
        {
            // Its front looks along the third axis.
            std::ranges::for_each(m_axes, [](Point& axis) { axis = {axis[0], axis[2], -axis[1]}; });
        }
    }

    Point Turn(const Point& point) const noexcept
    {
        return {Dot(m_axes[0], point), Dot(m_axes[1], point), Dot(m_axes[2], point)};
    }
    const Point& Towards() const noexcept { return m_axes[2]; }

private:
    std::array<Point, 3> m_axes{};
};

// The place of something on a side that repeats a picture, turns it around or goes on like its edge
int PixelAt(float place, Model::Material::Outside outside, int length) noexcept
{
    using Outside = Model::Material::Outside;
    const float whole = std::floor(place);
    const bool isTurned = outside == Outside::Mirrored && std::fmod(whole, 2.0f) != 0;
    const float inside = outside == Outside::Edge ? place : isTurned ? 1 - (place - whole) : place - whole;
    // What is no number is at the beginning.
    return inside > 0 ? std::min(static_cast<int>(std::min(inside, 1.0f) * static_cast<float>(length)), length - 1) : 0;
}

// What is on a triangle
struct Paint
{
    Color color{};
    std::array<Point, 3> normals{}; // at the corners, or nothing if it is flat
    std::array<std::array<float, 2>, 3> places{};
    const Model::Material* material = nullptr; // if there is a picture, or something else that is special
    const Picture* picture = nullptr;
};

class Canvas
{
public:
    struct Spot
    {
        float depth = -INFINITY; // higher is closer
        Point normal{};
        Color color{};
        bool isSheer = false; // Something behind it can be seen beside it.

        bool IsEmpty() const noexcept { return depth == -INFINITY; }
    };

    // Several spots become one pixel: as many in a row, and as many rows.
    Canvas(int pixels, int finer) : m_size(pixels * finer), m_finer(finer), m_spots(size_t{1} * m_size * m_size) {}

    int Size() const noexcept { return m_size; }
    const Spot& At(int x, int y) const noexcept { return m_spots[size_t{1} * y * m_size + x]; }

    // Something that nobody has made as a model could go on for minutes. Real ones put up to 30 things on top of each
    // other.
    bool IsTooMuch() const noexcept { return m_tries / m_size / m_size > kMostTries; }

    void DrawDot(const Point& middle, float width, const Color& color) noexcept
    {
        const int firstX = ToSpot(middle[0] - width / 2 + 0.5f);
        const int lastX = ToSpot(middle[0] + width / 2 - 0.5f);
        const int lastY = ToSpot(middle[1] + width / 2 - 0.5f);
        for (int y = ToSpot(middle[1] - width / 2 + 0.5f); y <= lastY; ++y)
        {
            for (int x = firstX; x <= lastX; ++x)
            {
                Put(x, y, {middle[2], {0, 0, 1}, color});
            }
        }
    }

    void DrawTriangle(const Corners& corners, const Paint& paint) noexcept
    {
        const auto& [a, b, c] = corners;
        Point normal = Cross(Subtract(b, a), Subtract(c, a));
        const float length = std::sqrt(Dot(normal, normal));
        // The corners go around it to the left, but on the canvas, the second axis goes down.
        const bool isBack = normal[2] > 0;
        if (isBack && paint.material && paint.material->isOneSided)
        {
            return;
        }
        // Everything that is seen looks at us. If nothing is left of it, only its edge is seen.
        const float scale = length > 0 ? (normal[2] < 0 ? -1 : 1) / length : 0;
        normal = {normal[0] * scale, normal[1] * scale, normal[2] * scale};
        const bool isRound = Dot(paint.normals[0], paint.normals[0]) > 0;
        const auto [top, bottom] = std::minmax({a[1], b[1], c[1]});
        const int lastY = ToSpot(bottom);
        for (int y = ToSpot(top); y <= lastY; ++y)
        {
            // Where this row meets the sides of the triangle
            const float row = std::clamp(static_cast<float>(y) + 0.5f, top, bottom);
            struct Crossing
            {
                float x = 0;
                Point shares{}; // of the three corners
            } left{INFINITY, {}}, right{-INFINITY, {}};
            for (size_t i = 0; i < 3; ++i)
            {
                const Point& from = corners[i];
                const Point& to = corners[(i + 1) % 3];
                if (row < std::min(from[1], to[1]) || row > std::max(from[1], to[1]))
                {
                    continue;
                }
                const float share = from[1] == to[1] ? 0 : (row - from[1]) / (to[1] - from[1]);
                Crossing crossing = {from[0] + (to[0] - from[0]) * share, {}};
                crossing.shares[i] = 1 - share;
                crossing.shares[(i + 1) % 3] = share;
                left = crossing.x < left.x ? crossing : left;
                right = crossing.x > right.x ? crossing : right;
            }
            // Even of the thinnest one, something has to be seen.
            const int middle = ToSpot((left.x + right.x) / 2);
            const int firstX = std::min(ToSpot(left.x + 0.5f), middle);
            const int lastX = std::max(ToSpot(right.x - 0.5f), middle);
            const float width = right.x > left.x ? right.x - left.x : 1;
            for (int x = firstX; x <= lastX; ++x)
            {
                const float way = (std::clamp(static_cast<float>(x) + 0.5f, left.x, right.x) - left.x) / width;
                const auto mix = [&](size_t i) { return left.shares[i] + (right.shares[i] - left.shares[i]) * way; };
                const Point shares = {mix(0), mix(1), mix(2)};
                const float depth = shares[0] * a[2] + shares[1] * b[2] + shares[2] * c[2];
                ++m_tries;
                if (depth <= At(x, y).depth)
                {
                    continue;
                }
                Spot spot = {depth, isRound ? NormalAt(paint, shares, normal) : normal, paint.color};
                if (!paint.material || Cover(spot, paint, shares, x, y))
                {
                    Put(x, y, spot);
                }
            }
        }
    }

    // Nobody knows which way a single point looks. But what is around it on the canvas tells it.
    void FindNormals(int reach) noexcept
    {
        const float gap = 4 * static_cast<float>(reach);
        for (int y = 0; y < m_size; ++y)
        {
            for (int x = 0; x < m_size; ++x)
            {
                Spot& spot = m_spots[size_t{1} * y * m_size + x];
                const auto slope = [&](int right, int down) {
                    float sum = 0;
                    int count = 0;
                    for (const int side : {-reach, reach})
                    {
                        const int otherX = std::clamp(x + side * right, 0, m_size - 1);
                        const int otherY = std::clamp(y + side * down, 0, m_size - 1);
                        const float difference = At(otherX, otherY).depth - spot.depth;
                        if (std::abs(difference) < gap)
                        {
                            sum += difference / static_cast<float>(side);
                            ++count;
                        }
                    }
                    return count > 0 ? sum / static_cast<float>(count) : 0;
                };
                if (!spot.IsEmpty())
                {
                    const Point normal = {-slope(1, 0), -slope(0, 1), 1};
                    const float length = std::sqrt(Dot(normal, normal));
                    spot.normal = {normal[0] / length, normal[1] / length, 1 / length};
                }
            }
        }
    }

private:
    static constexpr int64_t kMostTries = 250; // for every spot

    int ToSpot(float place) const noexcept
    {
        // What is no number is at the beginning.
        return place > 0 ? static_cast<int>(std::min(place, static_cast<float>(m_size - 1))) : 0;
    }

    static Point NormalAt(const Paint& paint, const Point& shares, const Point& flat) noexcept
    {
        Point normal{};
        for (size_t corner = 0; corner < 3; ++corner)
        {
            for (size_t axis = 0; axis < 3; ++axis)
            {
                normal[axis] += shares[corner] * paint.normals[corner][axis];
            }
        }
        const float length = std::sqrt(Dot(normal, normal));
        const float scale = (Dot(normal, flat) < 0 ? -1 : 1) / length;
        return length > 0 ? Point{normal[0] * scale, normal[1] * scale, normal[2] * scale} : flat;
    }

    // Puts the picture on it. False if there is a hole.
    bool Cover(Spot& spot, const Paint& paint, const Point& shares, int x, int y) const noexcept
    {
        const Model::Material& material = *paint.material;
        float opacity = material.opacity;
        if (paint.picture)
        {
            std::array<float, 2> place{};
            for (size_t corner = 0; corner < 3; ++corner)
            {
                place[0] += shares[corner] * paint.places[corner][0];
                place[1] += shares[corner] * paint.places[corner][1];
            }
            const int column = PixelAt(place[0], material.outside[0], paint.picture->width);
            const int row = PixelAt(place[1], material.outside[1], paint.picture->height);
            const uint8_t* const pixel =
                &paint.picture->pixels[size_t{4} * (size_t{1} * row * paint.picture->width + column)];
            for (size_t channel = 0; channel < 3; ++channel)
            {
                spot.color[channel] = static_cast<uint8_t>(spot.color[channel] * pixel[2 - channel] / 255);
            }
            const float alpha = paint.picture->hasAlpha ? static_cast<float>(pixel[3]) / 255 : 1;
            const bool isCut = material.threshold > 0;
            opacity *= material.threshold >= 1 ? 1 : isCut ? (alpha >= material.threshold ? 1 : 0) : alpha;
        }
        // What is half transparent only covers half of the spots of a pixel.
        const int spots = m_finer * m_finer;
        const int rank = ((y % m_finer * m_finer + x % m_finer) * 5 + 2) % spots;
        constexpr float kAlmostAll = 0.99f;
        spot.isSheer = opacity < kAlmostAll;
        return !spot.isSheer || (static_cast<float>(rank) + 0.5f) / static_cast<float>(spots) < opacity;
    }

    void Put(int x, int y, const Spot& spot) noexcept
    {
        Spot& known = m_spots[size_t{1} * y * m_size + x];
        if (spot.depth > known.depth)
        {
            known = spot;
        }
    }

    int m_size = 0;
    int m_finer = 1;
    int64_t m_tries = 0;
    std::vector<Spot> m_spots;
};

// Where something ends or changes its direction, there is a line, as in a drawing.
bool IsEdge(const Canvas& canvas, int x, int y) noexcept
{
    const Canvas::Spot& spot = canvas.At(x, y);
    const float gap = static_cast<float>(canvas.Size()) / 40;
    for (const auto& [right, down] : {std::pair(1, 0), std::pair(0, 1), std::pair(-1, 0), std::pair(0, -1)})
    {
        const int otherX = std::clamp(x + right, 0, canvas.Size() - 1);
        const int otherY = std::clamp(y + down, 0, canvas.Size() - 1);
        const Canvas::Spot& other = canvas.At(otherX, otherY);
        constexpr float kBent = 0.6f;
        const bool isLine =
            spot.depth - other.depth > gap || (!other.IsEmpty() && Dot(spot.normal, other.normal) < kBent);
        if (isLine && !spot.isSheer && !other.isSheer)
        {
            return true; // What is empty is infinitely far away.
        }
    }
    return false;
}

float BrightnessOf(const Canvas& canvas, int x, int y) noexcept
{
    constexpr Point kLight = {-0.45f, -0.65f, 0.61f}; // from the left and above, and the second axis goes down here
    const Point& normal = canvas.At(x, y).normal;
    const float bright = 0.46f + 0.48f * std::max(Dot(normal, kLight), 0.0f) + 0.16f * normal[2];
    return IsEdge(canvas, x, y) ? 0.6f * bright : bright;
}

// A damaged file can say that something is infinitely far away, or at no place at all. Nobody could calculate with
// that, so it is left out.
void KeepRealTriangles(Model& model) noexcept
{
    const auto isReal = [](const Model::Triangle& triangle) {
        constexpr float kFarthest = 1e12f;
        return std::ranges::all_of(triangle.corners, [](const Point& corner) {
            return std::ranges::all_of(corner, [](float number) { return std::abs(number) < kFarthest; });
        });
    };
    size_t kept = 0;
    for (size_t i = 0; i < model.triangles.size(); ++i)
    {
        if (!isReal(model.triangles[i]))
        {
            continue;
        }
        if (i < model.covers.size())
        {
            model.covers[kept] = model.covers[i];
        }
        model.triangles[kept++] = model.triangles[i];
    }
    model.triangles.resize(kept);
    model.covers.resize(std::min(model.covers.size(), kept));
}

} // namespace

ModelReader::ModelReader(Model model) : m_model(std::move(model))
{
    KeepRealTriangles(m_model);
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_model.triangles.empty());
}

Model::Point ModelReader::TowardsViewer() noexcept
{
    return View(2).Towards();
}

Picture ModelReader::Decode(int maxSize)
{
    const int size = maxSize > 0 && maxSize < kSize ? maxSize : kSize;
    constexpr int kLargestCanvas = 2048;
    const int finer = std::clamp(kLargestCanvas / size, 1, 3);
    Canvas canvas(size, finer);

    Box box;
    for (const auto& [corners, color] : m_model.triangles)
    {
        std::ranges::for_each(corners, [&](const Point& corner) { box.Include(corner); });
    }
    const View view(FindUp(m_model, box));
    Box seen;
    for (const auto& [corners, color] : m_model.triangles)
    {
        std::ranges::for_each(corners, [&](const Point& corner) { seen.Include(view.Turn(corner)); });
    }
    constexpr float kFilled = 0.94f;
    const auto side = static_cast<float>(canvas.Size());
    const float scale = side * kFilled / std::max({seen.Length(0), seen.Length(1), 1e-20f});
    const auto place = [&](const Point& corner) {
        const Point turned = view.Turn(corner);
        return Point{
            side / 2 + (turned[0] - seen.Middle(0)) * scale,
            side / 2 - (turned[1] - seen.Middle(1)) * scale,
            (turned[2] - seen.Middle(2)) * scale,
        };
    };
    // The fewer points there are, the larger they have to be, so that they look like a surface.
    const auto count = static_cast<float>(m_model.triangles.size());
    const float dot = std::clamp(2.5f * side / std::sqrt(count), 3.0f, side / 25);
    for (size_t i = 0; i < m_model.triangles.size() && !canvas.IsTooMuch(); ++i)
    {
        const auto& [corners, color] = m_model.triangles[i];
        if (m_model.isCloud)
        {
            canvas.DrawDot(place(corners[0]), dot, color);
            continue;
        }
        Paint paint{.color = color};
        if (i < m_model.covers.size())
        {
            const Model::Cover& cover = m_model.covers[i];
            paint.material = &m_model.materials[cover.material];
            paint.picture = paint.material->picture >= 0 ? &m_model.pictures[paint.material->picture] : nullptr;
            paint.places = cover.places;
            std::ranges::transform(cover.normals, paint.normals.begin(), [&](const Point& normal) {
                const Point turned = view.Turn(normal);
                return Point{turned[0], -turned[1], turned[2]};
            });
        }
        canvas.DrawTriangle({place(corners[0]), place(corners[1]), place(corners[2])}, paint);
    }

    if (m_model.isCloud)
    {
        canvas.FindNormals(static_cast<int>(2 * dot));
    }

    Picture picture{.width = size, .height = size, .hasAlpha = true};
    picture.pixels.resize(size_t{4} * size * size);
    for (int y = 0; y < size; ++y)
    {
        for (int x = 0; x < size; ++x)
        {
            std::array<float, 3> sums{};
            int covered = 0;
            for (int i = 0; i < finer * finer; ++i)
            {
                const int fineX = x * finer + i % finer;
                const int fineY = y * finer + i / finer;
                const Canvas::Spot& spot = canvas.At(fineX, fineY);
                if (spot.IsEmpty())
                {
                    continue;
                }
                ++covered;
                const float bright = BrightnessOf(canvas, fineX, fineY);
                for (size_t channel = 0; channel < 3; ++channel)
                {
                    sums[channel] += std::min(static_cast<float>(spot.color[channel]) * bright, 255.0f);
                }
            }
            uint8_t* const pixel = &picture.pixels[size_t{4} * (size_t{1} * y * size + x)];
            for (size_t channel = 0; channel < 3 && covered > 0; ++channel)
            {
                pixel[2 - channel] = static_cast<uint8_t>(sums[channel] / static_cast<float>(covered) + 0.5f);
            }
            pixel[3] = static_cast<uint8_t>(255 * covered / (finer * finer));
        }
    }
    return picture;
}

} // namespace lc
