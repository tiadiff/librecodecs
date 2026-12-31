#pragma once

// The lines and areas in models of buildings, as points: the outline of a room or of a piece of steel, for example.

#include "image/ifc_things.h"
#include "image/solid.h"

namespace lc::ifc
{

// Nothing if it is no curve, or one that nobody can draw. A closed one ends where it begins.
std::vector<step::Vector> ReadCurve(File& file, uint32_t id, int depth = 0);

// The points of IFCCARTESIANPOINTLIST3D or 2D
std::vector<step::Vector> ReadPointList(File& file, uint32_t id);

struct Profile
{
    std::vector<step::Area> areas;
    std::vector<step::Facet> lines; // which only have a length
};

Profile ReadProfile(File& file, uint32_t id, int depth = 0);

// The corners of a circle, or of a part of it, around the middle. The angles are in radians.
step::Facet MakeArc(double width, double height, double begin, double way);
step::Facet MakeRectangle(double width, double height, double radius = 0);

} // namespace lc::ifc
