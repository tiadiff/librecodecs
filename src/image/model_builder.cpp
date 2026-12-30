#include "pch.h"

#include "image/model_builder.h"

#include <algorithm>
#include <cmath>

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

void ModelBuilder::Add(const Corners& corners, const Model::Color& color, float opacity, const Corners& normals)
{
    constexpr size_t kMostTriangles = 8'000'000;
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

void AddSurface(ModelBuilder& builder, const Surface& surface, const Placement& placement)
{
    struct Face
    {
        size_t begin = 0;
        size_t end = 0;
        Point normal{}; // as long as its area is large
    };
    std::vector<Face> faces;
    for (size_t begin = 0; begin < surface.corners.size();)
    {
        const auto next =
            std::find(surface.corners.begin() + static_cast<ptrdiff_t>(begin), surface.corners.end(), Surface::kEnd);
        const auto end = static_cast<size_t>(next - surface.corners.begin());
        faces.push_back({begin, end});
        begin = end + 1;
    }
    std::vector<Point> points(surface.points.size());
    std::ranges::transform(surface.points, points.begin(), [&](const Point& point) { return placement.Move(point); });
    const auto pointOf = [&](size_t corner) {
        const uint32_t index = surface.corners[corner];
        return index < points.size() ? points[index] : Point{NAN, NAN, NAN}; // which is left out
    };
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
    const bool isRound = surface.crease > 0 || !surface.groups.empty();
    std::vector<uint32_t> begins(isRound ? points.size() + 1 : 0);
    std::vector<uint32_t> around;
    if (isRound)
    {
        for (const uint32_t index : surface.corners)
        {
            begins[index < points.size() ? index + 1 : 0] += index < points.size() ? 1 : 0;
        }
        for (size_t i = 1; i < begins.size(); ++i)
        {
            begins[i] += begins[i - 1];
        }
        around.resize(begins.back());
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
    }
    const float limit = std::cos(surface.crease);
    const auto groupOf = [&](size_t face) { return face < surface.groups.size() ? surface.groups[face] : 0; };
    const auto normalAt = [&](size_t face, size_t corner) {
        const uint32_t index = surface.corners[corner];
        if (!isRound || index >= points.size())
        {
            return Point();
        }
        constexpr uint32_t kMostAround = 64;
        const Point own = WithLengthOne(faces[face].normal);
        Point sum{};
        const uint32_t end = std::min(begins[index + 1], begins[index] + kMostAround);
        for (uint32_t i = begins[index]; i < end; ++i)
        {
            const Point& other = faces[around[i]].normal;
            const bool belongs =
                around[i] == face || (surface.groups.empty() ? Dot(own, WithLengthOne(other)) >= limit
                                                             : (groupOf(face) & groupOf(around[i])) != 0);
            for (size_t axis = 0; axis < 3 && belongs; ++axis)
            {
                sum[axis] += other[axis];
            }
        }
        return WithLengthOne(sum);
    };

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
    for (size_t face = 0; face < faces.size(); ++face)
    {
        for (size_t i = faces[face].begin + 2; i < faces[face].end; ++i)
        {
            const std::array<size_t, 3> corners = {faces[face].begin, i - 1, i};
            builder.Add({pointOf(corners[0]), pointOf(corners[1]), pointOf(corners[2])}, colorOf(face, corners),
                        surface.opacity,
                        {normalAt(face, corners[0]), normalAt(face, corners[1]), normalAt(face, corners[2])});
        }
    }
}

} // namespace lc
