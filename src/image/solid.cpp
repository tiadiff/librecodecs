#include "pch.h"

#include "image/model_builder.h"
#include "image/solid.h"

#include <algorithm>
#include <limits>
#include <optional>

namespace lc::step
{
namespace
{

// How large it is, at least roughly
double SizeOf(std::span<const Vector> corners) noexcept
{
    double size = 0;
    for (const Vector& corner : corners)
    {
        const Vector way = corner - corners[0];
        size = std::max({size, std::abs(way.x), std::abs(way.y), std::abs(way.z)});
    }
    return size;
}

double SizeOf(const Solid& solid) noexcept
{
    double size = 0;
    for (const Facet& facet : solid.facets)
    {
        for (const Vector& corner : facet)
        {
            const Vector way = corner - solid.facets[0][0];
            size = std::max({size, std::abs(way.x), std::abs(way.y), std::abs(way.z)});
        }
    }
    return size;
}

// The two directions in which an area with this normal looks largest, so that it goes around to the left
struct Axes
{
    double Vector::* right = &Vector::x;
    double Vector::* up = &Vector::y;
};

Axes AxesOf(const Vector& normal) noexcept
{
    const double x = std::abs(normal.x);
    const double y = std::abs(normal.y);
    const double z = std::abs(normal.z);
    if (x > y && x > z)
    {
        return normal.x > 0 ? Axes{&Vector::y, &Vector::z} : Axes{&Vector::z, &Vector::y};
    }
    if (y > z)
    {
        return normal.y > 0 ? Axes{&Vector::z, &Vector::x} : Axes{&Vector::x, &Vector::z};
    }
    return normal.z > 0 ? Axes{&Vector::x, &Vector::y} : Axes{&Vector::y, &Vector::x};
}

// Makes the hole a part of the outline, with a way there and back that has no width. The hole goes around to the right.
void Connect(Facet& outline, std::span<const Vector> hole, const Axes& axes)
{
    const auto [right, up] = axes;
    const size_t first = static_cast<size_t>(
        std::ranges::max_element(hole, {}, [&](const Vector& each) { return each.*right; }) - hole.begin());
    const Vector from = hole[first];
    // From the corner on the very right of the hole, look to the right for the next edge.
    double closest = std::numeric_limits<double>::infinity();
    size_t best = outline.size();
    for (size_t i = 0; i < outline.size(); ++i)
    {
        const Vector& a = outline[i];
        const Vector& b = outline[(i + 1) % outline.size()];
        if ((a.*up <= from.*up) == (b.*up <= from.*up))
        {
            continue;
        }
        const double share = (from.*up - a.*up) / (b.*up - a.*up);
        const double place = a.*right + share * (b.*right - a.*right);
        if (place >= from.*right && place < closest)
        {
            closest = place;
            best = a.*right > b.*right ? i : (i + 1) % outline.size();
        }
    }
    if (best == outline.size())
    {
        return; // It is not inside.
    }
    // Another corner can be in the way to the end of this edge. Then go to the one that is closest to straight ahead.
    const auto turn = [&](const Vector& a, const Vector& b, const Vector& c) {
        return (b.*right - a.*right) * (c.*up - a.*up) - (b.*up - a.*up) * (c.*right - a.*right);
    };
    Vector ahead = from;
    ahead.*right = closest;
    const Vector target = outline[best];
    const double side = turn(from, ahead, target);
    double least = std::numeric_limits<double>::infinity();
    for (size_t i = 0; i < outline.size() && side != 0; ++i)
    {
        const Vector& corner = outline[i];
        const double x = corner.*right - from.*right;
        const double y = std::abs(corner.*up - from.*up);
        const bool isInside = x > 0 && turn(from, ahead, corner) * side >= 0 &&
                              turn(ahead, target, corner) * side >= 0 && turn(target, from, corner) * side >= 0;
        const Vector& before = outline[(i + outline.size() - 1) % outline.size()];
        const Vector& after = outline[(i + 1) % outline.size()];
        const bool isFree = turn(before, corner, after) < 0 || i == best;
        if (isInside && isFree && y / x < least)
        {
            least = y / x;
            best = i;
        }
    }
    std::vector<Vector> added(hole.begin() + static_cast<ptrdiff_t>(first), hole.end());
    added.insert(added.end(), hole.begin(), hole.begin() + static_cast<ptrdiff_t>(first) + 1);
    added.push_back(outline[best]);
    outline.insert(outline.begin() + static_cast<ptrdiff_t>(best) + 1, added.begin(), added.end());
}

bool HasInwardCorner(std::span<const Vector> outline, const Vector& normal) noexcept
{
    for (size_t i = 0; i < outline.size(); ++i)
    {
        const Vector& a = outline[i];
        const Vector& b = outline[(i + 1) % outline.size()];
        const Vector& c = outline[(i + 2) % outline.size()];
        const Vector turn = Cross(b - a, c - b);
        if (Dot(turn, normal) < -1e-9 * Length(b - a) * Length(c - b) * Length(normal))
        {
            return true;
        }
    }
    return false;
}

// Some go around more than once without a corner that goes inwards.
bool IsPlain(std::span<const Vector> outline, const Vector& normal) noexcept
{
    double around = 0;
    for (size_t i = 0; i < outline.size(); ++i)
    {
        const Vector one = outline[(i + 1) % outline.size()] - outline[i];
        const Vector next = outline[(i + 2) % outline.size()] - outline[(i + 1) % outline.size()];
        around += std::atan2(Dot(Cross(one, next), normal) / Length(normal), Dot(one, next));
    }
    return around < 1.5 * kTurn && !HasInwardCorner(outline, normal);
}

// --- Cutting --------------------------------------------------------------------------------------------------------

bool IsOn(const Facet& facet, const Plane& plane, double exactness) noexcept
{
    return std::ranges::all_of(facet,
                               [&](const Vector& corner) { return std::abs(plane.DistanceTo(corner)) <= exactness; });
}

// The part behind the plane. Nothing if it only touches it.
Facet Behind(const Facet& facet, const Plane& plane, double exactness)
{
    Facet result;
    bool isBehind = false;
    for (size_t i = 0; i < facet.size(); ++i)
    {
        const Vector& from = facet[i];
        const Vector& to = facet[(i + 1) % facet.size()];
        const double begin = plane.DistanceTo(from);
        const double end = plane.DistanceTo(to);
        isBehind |= begin < -exactness;
        if (begin <= exactness)
        {
            result.push_back(from);
        }
        if ((begin > exactness && end < -exactness) || (begin < -exactness && end > exactness))
        {
            result.push_back(from + (to - from) * (begin / (begin - end)));
        }
    }
    return isBehind && result.size() > 2 ? std::move(result) : Facet();
}

// The part of a plane that is in the block. It is seen from outside of the plane.
Facet SideOf(const Plane& plane, const Block& block, double exactness)
{
    const Vector middle = block.corners[0] - plane.normal * plane.DistanceTo(block.corners[0]);
    const Vector other = std::abs(plane.normal.z) < 0.9 ? Vector{0, 0, 1} : Vector{1, 0, 0};
    const double size = 4 * SizeOf(block.corners);
    const Vector right = Normalize(Cross(other, plane.normal)) * size;
    const Vector up = Normalize(Cross(plane.normal, right)) * size;
    Facet side = {middle - right - up, middle + right - up, middle + right + up, middle - right + up};
    for (size_t i = 0; i < block.planes.size() && !side.empty(); ++i)
    {
        const Plane& each = block.planes[i];
        if (!IsOn(side, each, exactness))
        {
            side = Behind(side, each, exactness);
        }
        else if (Dot(each.normal, plane.normal) > 0)
        {
            return {}; // There is nothing in front of it.
        }
    }
    return side;
}

std::optional<Block> Behind(const Block& block, const Plane& plane, double exactness)
{
    const auto isBehind = [&](const Vector& corner) { return plane.DistanceTo(corner) < -exactness; };
    const auto isInFront = [&](const Vector& corner) { return plane.DistanceTo(corner) > exactness; };
    if (std::ranges::none_of(block.corners, isBehind))
    {
        return std::nullopt;
    }
    if (std::ranges::none_of(block.corners, isInFront))
    {
        return block;
    }
    Block result;
    std::ranges::remove_copy_if(block.corners, std::back_inserter(result.corners), isInFront);
    const Facet side = SideOf(plane, block, exactness);
    result.corners.insert(result.corners.end(), side.begin(), side.end());
    result.planes = block.planes;
    result.planes.push_back(plane);
    return result;
}

// Says how many times a piece had to be cut.
size_t Cut(Facet&& facet, const Block& tool, double exactness, std::vector<Facet>& result)
{
    // Leave it as it is if nothing of it is inside.
    size_t cuts = 0;
    Facet inside = facet;
    for (const Plane& plane : tool.planes)
    {
        ++cuts;
        const bool isOn = IsOn(inside, plane, exactness);
        if (isOn && Dot(NormalOf(inside), plane.normal) > 0)
        {
            continue; // Both end here.
        }
        inside = isOn ? Facet() : Behind(inside, plane, exactness);
        if (inside.empty())
        {
            result.push_back(std::move(facet));
            return cuts;
        }
    }
    Facet rest = std::move(facet);
    for (const Plane& plane : tool.planes)
    {
        if (!IsOn(rest, plane, exactness))
        {
            if (Facet front = Behind(rest, plane.Turned(), exactness); !front.empty())
            {
                result.push_back(std::move(front));
            }
            rest = Behind(rest, plane, exactness);
        }
    }
    return 3 * cuts;
}

} // namespace

Vector NormalOf(std::span<const Vector> corners) noexcept
{
    Vector normal;
    for (size_t i = 2; i < corners.size(); ++i)
    {
        normal = normal + Cross(corners[i - 1] - corners[0], corners[i] - corners[0]);
    }
    return normal;
}

void CleanUp(Facet& outline)
{
    const double least = 1e-9 * SizeOf(outline);
    const auto isSame = [&](const Vector& a, const Vector& b) { return Length(a - b) <= least; };
    const auto tail = std::ranges::unique(outline, isSame);
    outline.erase(tail.begin(), tail.end());
    while (outline.size() > 1 && isSame(outline.front(), outline.back()))
    {
        outline.pop_back();
    }
    if (outline.size() < 3 || Length(NormalOf(outline)) <= least * least)
    {
        outline.clear();
    }
}

std::vector<Facet> SplitArea(const Area& area)
{
    Facet outline = area.outline;
    const Vector normal = NormalOf(outline);
    if (outline.size() < 3)
    {
        return {};
    }
    if (area.holes.empty() && (outline.size() == 3 || IsPlain(outline, normal)))
    {
        return {std::move(outline)};
    }
    const Axes axes = AxesOf(normal);
    std::vector<Facet> holes;
    for (Facet hole : area.holes)
    {
        CleanUp(hole);
        if (Dot(NormalOf(hole), normal) > 0)
        {
            std::ranges::reverse(hole);
        }
        if (!hole.empty())
        {
            holes.push_back(std::move(hole));
        }
    }
    // Those on the right come first, so that the way of the others does not cross them.
    const auto rightOf = [&](const Facet& hole) {
        return std::ranges::max(hole, {}, [&](const Vector& corner) { return corner.*axes.right; }).*axes.right;
    };
    std::ranges::sort(holes, std::ranges::greater(), rightOf);
    for (const Facet& hole : holes)
    {
        Connect(outline, hole, axes);
    }
    std::vector<Model::Point> points;
    for (const Vector& corner : outline)
    {
        const Vector way = corner - outline[0];
        points.push_back({static_cast<float>(way.x), static_cast<float>(way.y), static_cast<float>(way.z)});
    }
    std::vector<Facet> facets;
    FaceSplitter splitter;
    for (const auto& [a, b, c] : splitter.Split(points))
    {
        facets.push_back({outline[a], outline[b], outline[c]});
    }
    return facets;
}

Solid Extrude(const Area& area, const Vector& way)
{
    Solid solid;
    const bool isTurned = NormalOf(area.outline).z * way.z < 0;
    const double size = std::max(SizeOf(area.outline), Length(way));
    if (area.outline.size() < 3 || std::abs(way.z) <= 1e-9 * size)
    {
        return solid;
    }
    const auto addSides = [&](std::span<const Vector> outline, bool isOther) {
        for (size_t i = 0; i < outline.size(); ++i)
        {
            const Vector& a = outline[isOther ? (i + 1) % outline.size() : i];
            const Vector& b = outline[isOther ? i : (i + 1) % outline.size()];
            solid.facets.push_back({a, b, b + way, a + way});
        }
    };
    addSides(area.outline, isTurned);
    for (const Facet& hole : area.holes)
    {
        addSides(hole, NormalOf(hole).z * way.z > 0);
    }
    for (Facet& bottom : SplitArea(area))
    {
        if (!isTurned)
        {
            std::ranges::reverse(bottom); // It is seen from below.
        }
        Block block{.corners = bottom};
        Facet top;
        for (size_t i = 0; i < bottom.size(); ++i)
        {
            const Vector edge = bottom[(i + 1) % bottom.size()] - bottom[i];
            const Vector normal = Normalize(Cross(way, edge));
            top.push_back(bottom[bottom.size() - 1 - i] + way);
            if (Length(normal) > 0)
            {
                block.planes.push_back({normal, Dot(normal, bottom[i])});
            }
        }
        const Vector up = {0, 0, way.z > 0 ? 1.0 : -1.0};
        block.planes.push_back({up * -1, Dot(up * -1, bottom[0])});
        block.planes.push_back({up, Dot(up, top[0])});
        block.corners.insert(block.corners.end(), top.begin(), top.end());
        solid.blocks.push_back(std::move(block));
        solid.facets.push_back(std::move(bottom));
        solid.facets.push_back(std::move(top));
    }
    return solid;
}

Solid Extrude(std::span<const Vector> line, const Vector& way)
{
    Solid solid;
    for (size_t i = 1; i < line.size(); ++i)
    {
        solid.facets.push_back({line[i - 1], line[i], line[i] + way, line[i - 1] + way});
    }
    return solid;
}

namespace
{

// Connects the outlines of the same area at several places.
Solid ConnectAreas(const Area& area, std::span<const Frame> frames, bool isClosed)
{
    Solid solid;
    const auto addSides = [&](std::span<const Vector> outline, bool isOther) {
        for (size_t place = 1; place < frames.size(); ++place)
        {
            for (size_t i = 0; i < outline.size(); ++i)
            {
                const Vector& a = outline[isOther ? (i + 1) % outline.size() : i];
                const Vector& b = outline[isOther ? i : (i + 1) % outline.size()];
                const Frame& from = frames[place - 1];
                const Frame& to = frames[place];
                solid.facets.push_back({from.ToWorld(a), from.ToWorld(b), to.ToWorld(b)});
                solid.facets.push_back({from.ToWorld(a), to.ToWorld(b), to.ToWorld(a)});
            }
        }
    };
    addSides(area.outline, NormalOf(area.outline).z < 0);
    for (const Facet& hole : area.holes)
    {
        addSides(hole, NormalOf(hole).z > 0);
    }
    if (!isClosed && !frames.empty())
    {
        for (Facet piece : SplitArea(area))
        {
            if (NormalOf(piece).z < 0)
            {
                std::ranges::reverse(piece);
            }
            Facet end;
            std::ranges::transform(piece, std::back_inserter(end),
                                   [&](const Vector& corner) { return frames.back().ToWorld(corner); });
            solid.facets.push_back(std::move(end));
            std::ranges::reverse(piece);
            std::ranges::for_each(piece, [&](Vector& corner) { corner = frames.front().ToWorld(corner); });
            solid.facets.push_back(std::move(piece));
        }
    }
    return solid;
}

} // namespace

Solid Revolve(const Area& area, const Vector& origin, const Vector& axis, double angle)
{
    const Vector z = Normalize(axis);
    if (area.outline.size() < 3 || Length(z) == 0 || angle == 0)
    {
        return {};
    }
    const double turn = std::clamp(angle, -kTurn, kTurn);
    const size_t count = CountOf(std::ceil(std::abs(turn) / kTurn * 24), 1, 24);
    std::vector<Frame> frames;
    for (size_t i = 0; i <= count; ++i)
    {
        const double way = turn * static_cast<double>(i) / static_cast<double>(count);
        const auto turned = [&](const Vector& each) {
            return each * std::cos(way) + Cross(z, each) * std::sin(way) + z * (Dot(z, each) * (1 - std::cos(way)));
        };
        frames.push_back({origin - turned(origin), turned({1, 0, 0}), turned({0, 1, 0}), turned({0, 0, 1})});
    }
    Solid solid = ConnectAreas(area, frames, std::abs(turn) > kTurn * 0.9999);
    // It is inside out if the area moves to where its back is.
    const Vector forward = Cross(z, area.outline[0] - origin) * turn;
    double way = forward.z;
    for (const Vector& corner : area.outline)
    {
        const double each = (Cross(z, corner - origin) * turn).z;
        way = std::abs(each) > std::abs(way) ? each : way;
    }
    if (way < 0)
    {
        std::ranges::for_each(solid.facets, [](Facet& facet) { std::ranges::reverse(facet); });
    }
    return solid;
}

Solid Sweep(const Area& area, std::span<const Vector> line, const Vector& first)
{
    std::vector<Frame> frames;
    Vector x = first;
    for (size_t i = 0; i < line.size(); ++i)
    {
        const Vector before =
            Normalize(i > 0 ? line[i] - line[i - 1] : line[std::min<size_t>(1, line.size() - 1)] - line[0]);
        const Vector after = i + 1 < line.size() ? Normalize(line[i + 1] - line[i]) : before;
        Frame frame{.origin = line[i], .z = Normalize(before + after)};
        frame.z = Length(frame.z) > 0 ? frame.z : after;
        // At a corner, everything is wider in the direction of the turn.
        const double share = std::max(std::sqrt(std::max(0.0, (1 + Dot(before, after)) / 2)), 0.2);
        Vector across = x - frame.z * Dot(x, frame.z);
        if (Length(across) < 1e-6)
        {
            across = Cross(std::abs(frame.z.x) < 0.9 ? Vector{1, 0, 0} : Vector{0, 1, 0}, frame.z);
        }
        x = Normalize(across);
        frame.x = x;
        frame.y = Cross(frame.z, x);
        const Vector bend = Normalize(after - before);
        const auto widen = [&](const Vector& axis) { return axis + bend * (Dot(axis, bend) * (1 / share - 1)); };
        frame.x = widen(frame.x);
        frame.y = widen(frame.y);
        frames.push_back(frame);
    }
    const bool isClosed = line.size() > 3 && Length(line.front() - line.back()) <= 1e-9 * SizeOf(line);
    return frames.size() > 1 ? ConnectAreas(area, frames, isClosed) : Solid();
}

void Move(Block& block, const Frame& frame)
{
    // Normals turn in another way if the axes do not have the same length.
    const bool isTurned = Dot(Cross(frame.x, frame.y), frame.z) < 0;
    for (Plane& plane : block.planes)
    {
        const Vector& normal = plane.normal;
        const Vector point = frame.ToWorld(normal * plane.place);
        const Vector moved = Cross(frame.y, frame.z) * normal.x + Cross(frame.z, frame.x) * normal.y +
                             Cross(frame.x, frame.y) * normal.z;
        plane.normal = Normalize(moved) * (isTurned ? -1 : 1);
        plane.place = Dot(plane.normal, point);
    }
    std::ranges::for_each(block.corners, [&](Vector& corner) { corner = frame.ToWorld(corner); });
}

void Move(Solid& solid, const Frame& frame)
{
    const bool isTurned = Dot(Cross(frame.x, frame.y), frame.z) < 0;
    for (Facet& facet : solid.facets)
    {
        std::ranges::for_each(facet, [&](Vector& corner) { corner = frame.ToWorld(corner); });
        if (isTurned)
        {
            std::ranges::reverse(facet);
        }
    }
    std::ranges::for_each(solid.blocks, [&](Block& block) { Move(block, frame); });
}

void Append(Solid& solid, Solid&& other)
{
    std::ranges::move(other.facets, std::back_inserter(solid.facets));
    std::ranges::move(other.blocks, std::back_inserter(solid.blocks));
}

static bool IsSimple(const Solid& solid) noexcept
{
    constexpr size_t kMostFacets = 500;
    return solid.facets.size() >= 4 && solid.facets.size() <= kMostFacets;
}

std::vector<Block> BlocksOf(const Solid& solid)
{
    if (!solid.blocks.empty() || !IsSimple(solid))
    {
        return solid.blocks;
    }
    const double exactness = 1e-5 * SizeOf(solid);
    Block block;
    Vector sum; // of all normals, which is nothing if it is closed
    double area = 0;
    for (const Facet& facet : solid.facets)
    {
        const Vector normal = Normalize(NormalOf(facet));
        sum = sum + NormalOf(facet);
        area += Length(NormalOf(facet));
        const Plane plane = {normal, Dot(normal, facet[0])};
        const auto isSame = [&](const Plane& each) {
            return Dot(each.normal, normal) > 1 - 1e-9 && std::abs(each.DistanceTo(facet[0])) <= exactness;
        };
        if (Length(normal) > 0 && std::ranges::none_of(block.planes, isSame))
        {
            block.planes.push_back(plane);
        }
        block.corners.insert(block.corners.end(), facet.begin(), facet.end());
    }
    const auto isBehindAll = [&](const Vector& corner) {
        return std::ranges::all_of(block.planes,
                                   [&](const Plane& plane) { return plane.DistanceTo(corner) <= exactness; });
    };
    const bool isClosed = block.planes.size() >= 4 && Length(sum) <= 1e-3 * area;
    return isClosed && std::ranges::all_of(block.corners, isBehindAll) ? std::vector<Block>{std::move(block)}
                                                                       : std::vector<Block>();
}

uint64_t Cut(Solid& solid, const Block& tool)
{
    if (solid.facets.empty() || tool.planes.empty())
    {
        return 0;
    }
    const double exactness = 1e-6 * SizeOf(solid);
    // Nobody knew its blocks until now, so all sides are compared with each other.
    size_t cuts = solid.blocks.empty() && IsSimple(solid) ? solid.facets.size() * solid.facets.size() / 50 : 0;
    solid.blocks = BlocksOf(solid);
    std::vector<Facet> facets;
    for (Facet& facet : solid.facets)
    {
        cuts += Cut(std::move(facet), tool, exactness, facets);
    }
    std::vector<Block> blocks;
    for (Block& block : solid.blocks)
    {
        const bool isFarAway = std::ranges::any_of(tool.planes, [&](const Plane& plane) {
            return std::ranges::all_of(block.corners,
                                       [&](const Vector& corner) { return plane.DistanceTo(corner) > exactness; });
        });
        if (isFarAway)
        {
            blocks.push_back(std::move(block));
            continue;
        }
        // One can see the sides of the tool where the body goes on behind them.
        cuts += 2 * tool.planes.size() * (tool.planes.size() + block.planes.size());
        for (size_t i = 0; i < tool.planes.size(); ++i)
        {
            Facet side = SideOf(tool.planes[i], block, exactness);
            for (size_t j = 0; j < tool.planes.size() && !side.empty(); ++j)
            {
                side = i == j ? std::move(side) : Behind(side, tool.planes[j], exactness);
            }
            if (!side.empty())
            {
                std::ranges::reverse(side);
                facets.push_back(std::move(side));
            }
        }
        std::optional<Block> rest = std::move(block);
        for (size_t i = 0; i < tool.planes.size() && rest; ++i)
        {
            if (auto piece = Behind(*rest, tool.planes[i].Turned(), exactness))
            {
                blocks.push_back(std::move(*piece));
            }
            rest = Behind(*rest, tool.planes[i], exactness);
        }
    }
    solid.facets = std::move(facets);
    solid.blocks = std::move(blocks);
    constexpr uint64_t kSteps = 100; // for one cut
    return kSteps * cuts;
}

} // namespace lc::step
