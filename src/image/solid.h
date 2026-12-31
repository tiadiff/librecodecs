#pragma once

// Bodies with flat sides, from which others can be cut, such as walls with windows. Where something has been cut out,
// one can see how thick they are.

#include "image/step_geometry.h"

#include <span>
#include <vector>

namespace lc::step
{

// A flat piece of a surface without a corner that goes inwards. Seen from outside, its corners go around to the left.
using Facet = std::vector<Vector>;

// An area with holes, in any plane
struct Area
{
    Facet outline;
    std::vector<Facet> holes;
};

struct Plane
{
    Vector normal; // to the outside
    double place = 0;

    double DistanceTo(const Vector& point) const noexcept { return Dot(normal, point) - place; }
    Plane Turned() const noexcept { return {normal * -1, -place}; }
};

// What is behind all of its planes
struct Block
{
    std::vector<Plane> planes;
    std::vector<Vector> corners; // Nothing if it has no end, such as one half of the world.
};

struct Solid
{
    std::vector<Facet> facets;
    std::vector<Block> blocks; // of which it consists. Nothing if nobody knows.
};

// As long as its area is large
Vector NormalOf(std::span<const Vector> corners) noexcept;
// Goes around the area to the left if one looks at it from where the normal goes.
std::vector<Facet> SplitArea(const Area& area);
// Takes away the corners that are the same as the one before. Nothing is left if it is no area.
void CleanUp(Facet& outline);

// The area is across to the third axis.
Solid Extrude(const Area& area, const Vector& way);
Solid Extrude(std::span<const Vector> line, const Vector& way); // Only a surface
// Turns the area around an axis, by an angle in radians.
Solid Revolve(const Area& area, const Vector& origin, const Vector& axis, double angle);
// Moves the area along a line. Its first axis stays as close as possible to this direction.
Solid Sweep(const Area& area, std::span<const Vector> line, const Vector& first);

// The frame can also make it larger, or turn it inside out.
void Move(Solid& solid, const Frame& frame);
void Move(Block& block, const Frame& frame);
void Append(Solid& solid, Solid&& other);
// The blocks of a body, or itself if none of its corners goes inwards. Nothing if nobody knows.
std::vector<Block> BlocksOf(const Solid& solid);

// Says how much work it was, about one step for every nanosecond. With each cut, there can be more pieces for the next
// one.
uint64_t Cut(Solid& solid, const Block& tool);

} // namespace lc::step
