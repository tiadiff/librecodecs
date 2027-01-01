#include "pch.h"

#include "image/model_builder.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

#include <wincodec.h>

namespace lc
{

using Point = Model::Point;

float Dot(const Point& a, const Point& b) noexcept
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

Point Cross(const Point& a, const Point& b) noexcept
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}

Point Subtract(const Point& a, const Point& b) noexcept
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

Point WithLengthOne(const Point& a) noexcept
{
    const float length = std::sqrt(Dot(a, a));
    return length > 0 && std::isfinite(length) ? Point{a[0] / length, a[1] / length, a[2] / length} : Point();
}

static constexpr size_t kMostTriangles = 8'000'000;

void ModelBuilder::Expect(size_t triangles)
{
    m_model.triangles.reserve(std::min(triangles, kMostTriangles));
    m_model.covers.reserve(std::min(triangles, kMostTriangles));
}

void ModelBuilder::Add(const Corners& corners, const Model::Color& color, float opacity, const Corners& normals)
{
    constexpr float kFarAway = 1e12f;
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), Count() >= kMostTriangles);
    for (const Point& corner : corners)
    {
        // Also finds out whether these are numbers.
        if (!std::ranges::all_of(corner, [](float place) { return std::abs(place) < kFarAway; }))
        {
            return;
        }
    }
    constexpr float kSheerest = 0.05f; // More would not be seen.
    opacity = std::isfinite(opacity) ? std::clamp(opacity, kSheerest, 1.0f) : 1;
    auto& materials = m_model.materials;
    const auto found = std::ranges::find(materials, opacity, &Model::Material::opacity);
    const size_t material = static_cast<size_t>(found - materials.begin());
    constexpr size_t kMostMaterials = 256;
    if (found == materials.end() && materials.size() < kMostMaterials)
    {
        materials.push_back({.opacity = opacity});
    }
    m_model.triangles.push_back({corners, color});
    m_model.covers.push_back({.normals = normals, .material = std::min(material, materials.size() - 1)});
}

Model ModelBuilder::Finish(Model::Up up) &&
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_model.triangles.empty());
    m_model.up = up;
    return std::move(m_model);
}

std::span<const FaceSplitter::Triangle> FaceSplitter::Split(std::span<const Point> corners)
{
    m_triangles.clear();
    if (corners.size() <= 3 || !CutCorners(corners))
    {
        // They can all begin at the same corner, as long as nothing goes inwards.
        for (uint32_t i = 2; i < corners.size(); ++i)
        {
            m_triangles.push_back({0, i - 1, i});
        }
    }
    return m_triangles;
}

// Takes one corner after the other away if nothing else is in its triangle. False if this is not necessary.
bool FaceSplitter::CutCorners(std::span<const Point> corners)
{
    Point normal{};
    for (size_t i = 2; i < corners.size(); ++i)
    {
        const Point part = Cross(Subtract(corners[i - 1], corners[0]), Subtract(corners[i], corners[0]));
        for (size_t axis = 0; axis < normal.size(); ++axis)
        {
            normal[axis] += part[axis];
        }
    }
    // It is enough to look at the face along the axis that it is most likely to be across to.
    const std::array<float, 3> sizes = {std::abs(normal[0]), std::abs(normal[1]), std::abs(normal[2])};
    const size_t axis = static_cast<size_t>(std::ranges::max_element(sizes) - sizes.begin());
    const size_t right = (axis + 1) % 3;
    const size_t up = (axis + 2) % 3;
    const double side = normal[axis] < 0 ? -1 : 1;
    // Below 0 if the way from one to the next turns in the other direction than that around the face
    const auto turnAt = [&](uint32_t from, uint32_t corner, uint32_t next) {
        const double x = double{corners[corner][right]} - corners[from][right];
        const double y = double{corners[corner][up]} - corners[from][up];
        return side * (x * (double{corners[next][up]} - corners[from][up]) -
                       y * (double{corners[next][right]} - corners[from][right]));
    };
    m_left.resize(corners.size());
    std::iota(m_left.begin(), m_left.end(), 0u);
    bool isInward = false;
    for (size_t i = 0; i < m_left.size() && !isInward; ++i)
    {
        isInward = turnAt(m_left[i], m_left[(i + 1) % m_left.size()], m_left[(i + 2) % m_left.size()]) < 0;
    }
    if (!isInward)
    {
        return false;
    }
    constexpr size_t kMostEffort = 100'000'000;
    size_t place = 0;
    for (size_t misses = 0; m_left.size() > 3 && misses < m_left.size() && m_effort < kMostEffort;)
    {
        const size_t count = m_left.size();
        place %= count;
        const uint32_t a = m_left[(place + count - 1) % count];
        const uint32_t b = m_left[place];
        const uint32_t c = m_left[(place + 1) % count];
        // Faces with holes have two corners at the same place.
        const auto isInTheWay = [&](uint32_t other) {
            const Point& point = corners[other];
            return point != corners[a] && point != corners[b] && point != corners[c] && turnAt(a, b, other) >= 0 &&
                   turnAt(b, c, other) >= 0 && turnAt(c, a, other) >= 0;
        };
        const double area = turnAt(a, b, c);
        if (area < 0 || (area > 0 && std::ranges::any_of(m_left, isInTheWay)))
        {
            ++misses;
            ++place;
        }
        else
        {
            if (area > 0)
            {
                m_triangles.push_back({a, b, c});
            }
            m_left.erase(m_left.begin() + static_cast<ptrdiff_t>(place));
            misses = 0;
            ++place; // Otherwise, there would be many narrow ones around one corner.
        }
        m_effort += count;
    }
    // If it crosses itself, nobody knows what is meant.
    for (size_t i = 2; i < m_left.size(); ++i)
    {
        m_triangles.push_back({m_left[0], m_left[i - 1], m_left[i]});
    }
    return true;
}

namespace
{

struct Face
{
    size_t begin = 0;
    size_t end = 0;
    Point normal{}; // as long as its area is large
};

std::vector<Face> FindFaces(const Surface& surface)
{
    std::vector<Face> faces;
    for (size_t begin = 0; begin < surface.corners.size();)
    {
        const auto next =
            std::find(surface.corners.begin() + static_cast<ptrdiff_t>(begin), surface.corners.end(), Surface::kEnd);
        const auto end = static_cast<size_t>(next - surface.corners.begin());
        faces.push_back({begin, end});
        begin = end + 1;
    }
    return faces;
}

// What is not there becomes something that is left out later.
Point PointAt(const Surface& surface, std::span<const Point> points, size_t corner) noexcept
{
    const uint32_t index = surface.corners[corner];
    return index < points.size() ? points[index] : Point{NAN, NAN, NAN};
}

std::vector<Point> FindNormals(const Surface& surface, std::span<const Point> points, std::span<Face> faces)
{
    if (surface.crease <= 0 && surface.groups.empty())
    {
        return {};
    }
    const auto pointOf = [&](size_t corner) { return PointAt(surface, points, corner); };
    for (Face& face : faces)
    {
        for (size_t i = face.begin + 2; i < face.end; ++i)
        {
            const Point first = pointOf(face.begin);
            const Point part = Cross(Subtract(pointOf(i - 1), first), Subtract(pointOf(i), first));
            for (size_t axis = 0; axis < 3 && std::isfinite(part[axis]); ++axis)
            {
                face.normal[axis] += part[axis];
            }
        }
    }

    // Which faces meet at a point
    std::vector<uint32_t> begins(points.size() + 1);
    for (const uint32_t index : surface.corners)
    {
        begins[index < points.size() ? index + 1 : 0] += index < points.size() ? 1 : 0;
    }
    for (size_t i = 1; i < begins.size(); ++i)
    {
        begins[i] += begins[i - 1];
    }
    std::vector<uint32_t> around(begins.back());
    std::vector<uint32_t> places(begins.begin(), begins.end() - 1);
    for (size_t i = 0; i < faces.size(); ++i)
    {
        for (size_t corner = faces[i].begin; corner < faces[i].end; ++corner)
        {
            const uint32_t index = surface.corners[corner];
            if (index < points.size())
            {
                around[places[index]++] = static_cast<uint32_t>(i);
            }
        }
    }
    std::vector<Point> units(faces.size());
    std::ranges::transform(faces, units.begin(), [](const Face& face) { return WithLengthOne(face.normal); });
    const float limit = std::cos(surface.crease);
    const auto groupOf = [&](size_t face) { return face < surface.groups.size() ? surface.groups[face] : 0; };
    std::vector<Point> normals(surface.corners.size());
    for (size_t face = 0; face < faces.size(); ++face)
    {
        for (size_t corner = faces[face].begin; corner < faces[face].end; ++corner)
        {
            const uint32_t index = surface.corners[corner];
            if (index >= points.size())
            {
                continue;
            }
            constexpr uint32_t kMostAround = 64;
            Point sum{};
            const uint32_t end = std::min(begins[index + 1], begins[index] + kMostAround);
            for (uint32_t i = begins[index]; i < end; ++i)
            {
                const Point& other = faces[around[i]].normal;
                const bool belongs =
                    around[i] == face || (surface.groups.empty() ? Dot(units[face], units[around[i]]) >= limit
                                                                 : (groupOf(face) & groupOf(around[i])) != 0);
                for (size_t axis = 0; axis < 3 && belongs; ++axis)
                {
                    sum[axis] += other[axis];
                }
            }
            normals[corner] = WithLengthOne(sum);
        }
    }
    return normals;
}

} // namespace

std::vector<Point> FindNormals(const Surface& surface)
{
    std::vector<Face> faces = FindFaces(surface);
    return FindNormals(surface, surface.points, faces);
}

void AddSurface(ModelBuilder& builder, const Surface& surface, const Placement& placement)
{
    std::vector<Face> faces = FindFaces(surface);
    std::vector<Point> points(surface.points.size());
    std::ranges::transform(surface.points, points.begin(), [&](const Point& point) { return placement.Move(point); });
    const std::vector<Point> normals = FindNormals(surface, points, faces);
    const auto normalAt = [&](size_t corner) { return corner < normals.size() ? normals[corner] : Point(); };

    const auto colorOf = [&](size_t face, const std::array<size_t, 3>& corners) {
        if (surface.cornerColors.empty())
        {
            return surface.faceColors.empty()         ? Model::kPlastic
                   : face < surface.faceColors.size() ? surface.faceColors[face]
                                                      : surface.faceColors.back();
        }
        Model::Color color{};
        for (size_t channel = 0; channel < color.size(); ++channel)
        {
            int sum = 1;
            for (const size_t corner : corners)
            {
                sum += surface.cornerColors[std::min(corner, surface.cornerColors.size() - 1)][channel];
            }
            color[channel] = static_cast<uint8_t>(sum / 3);
        }
        return color;
    };
    FaceSplitter splitter;
    std::vector<Point> around;
    for (size_t face = 0; face < faces.size(); ++face)
    {
        const size_t begin = faces[face].begin;
        around.clear();
        for (size_t corner = begin; corner < faces[face].end; ++corner)
        {
            around.push_back(PointAt(surface, points, corner));
        }
        for (const auto& [a, b, c] : splitter.Split(around))
        {
            builder.Add({around[a], around[b], around[c]}, colorOf(face, {begin + a, begin + b, begin + c}),
                        surface.opacity, {normalAt(begin + a), normalAt(begin + b), normalAt(begin + c)});
        }
    }
}

static constexpr uint32_t kAround = 32;

Surface MakeBox(const Point& size)
{
    Surface box;
    for (int i = 0; i < 8; ++i)
    {
        box.points.push_back(
            {(i & 1 ? 0.5f : -0.5f) * size[0], (i & 2 ? 0.5f : -0.5f) * size[1], (i & 4 ? 0.5f : -0.5f) * size[2]});
    }
    constexpr uint32_t kEnd = Surface::kEnd;
    box.corners = {0, 1, 3, 2, kEnd, 4, 5, 7, 6, kEnd, 0, 1, 5, 4, kEnd,
                   2, 3, 7, 6, kEnd, 0, 2, 6, 4, kEnd, 1, 3, 7, 5, kEnd};
    return box;
}

// Rows of points around the second axis, with a face between four of them
static Surface MakeRound(const std::vector<std::array<float, 2>>& rows)
{
    Surface round{.crease = 1};
    for (const auto& [radius, height] : rows)
    {
        for (uint32_t i = 0; i < kAround; ++i)
        {
            const float angle = 2 * std::numbers::pi_v<float> * static_cast<float>(i) / kAround;
            round.points.push_back({radius * std::sin(angle), height, radius * std::cos(angle)});
        }
    }
    for (uint32_t row = 1; row < rows.size(); ++row)
    {
        for (uint32_t i = 0; i < kAround; ++i)
        {
            const uint32_t next = (i + 1) % kAround;
            const uint32_t below = (row - 1) * kAround;
            const uint32_t above = row * kAround;
            round.corners.insert(round.corners.end(),
                                 {below + i, below + next, above + next, above + i, Surface::kEnd});
        }
    }
    return round;
}

Surface MakeSphere(float radius)
{
    constexpr int kRows = 16;
    std::vector<std::array<float, 2>> rows;
    for (int i = 0; i <= kRows; ++i)
    {
        const float angle = std::numbers::pi_v<float> * static_cast<float>(i) / kRows;
        rows.push_back({radius * std::sin(angle), -radius * std::cos(angle)});
    }
    return MakeRound(rows);
}

Surface MakeCone(float bottom, float top, float height)
{
    return MakeRound({{0, -height / 2},
                      {bottom, -height / 2},
                      {bottom, -height / 2},
                      {top, height / 2},
                      {top, height / 2},
                      {0, height / 2}});
}

} // namespace lc
