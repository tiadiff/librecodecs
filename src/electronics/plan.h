#pragma once

// Drawings of circuits, in millimetres. y goes down, and everything is above what was added before.

#include "office/simple_page.h"

namespace lc
{

struct PlanPlace
{
    double x = 0;
    double y = 0;

    bool operator==(const PlanPlace&) const = default;
};
using PlanPlaces = std::vector<PlanPlace>;

// How a part is turned, mirrored and moved
struct PlanTurn
{
    double xx = 1;
    double xy = 0;
    double yx = 0;
    double yy = 1;
    PlanPlace middle;

    // The angle is that of a clock that goes backwards, in degrees. If it is mirrored, that comes first.
    static PlanTurn By(double degrees, const PlanPlace& middle = {}, bool isMirrored = false) noexcept;

    PlanPlace operator()(const PlanPlace& place) const noexcept
    {
        return {xx * place.x + xy * place.y + middle.x, yx * place.x + yy * place.y + middle.y};
    }
    PlanPlaces operator()(PlanPlaces places) const
    {
        std::ranges::for_each(places, [&](PlanPlace& place) { place = (*this)(place); });
        return places;
    }
};

// A part of a circle as a line with corners. The angles are measured like above, and the last one can be larger than
// 360.
PlanPlaces MakeArc(const PlanPlace& middle, double radius, double begin, double end);
// The same through three places
PlanPlaces MakeArc(const PlanPlace& first, const PlanPlace& middle, const PlanPlace& last);
PlanPlaces MakeCircle(const PlanPlace& middle, double radius);
// Two places attract the line between the first and the last one.
PlanPlaces MakeCurve(const PlanPlaces& places);

struct PlanEdges
{
    PlanPlace least{INFINITY, INFINITY};
    PlanPlace most{-INFINITY, -INFINITY};

    void Add(const PlanPlaces& places, double around = 0) noexcept;
    bool IsEmpty() const noexcept { return !(most.x >= least.x && most.y >= least.y); }
    double Width() const noexcept { return most.x - least.x; }
    double Height() const noexcept { return most.y - least.y; }
};

struct PlanLabel
{
    std::wstring text;
    PlanPlace place;
    double height = 1; // of a capital letter
    double angle = 0;
    Side across = Side::Middle;
    Side down = Side::Middle;
};

class Plan
{
public:
    // Throws when that is no place for anything. No line is thinner than this, in points.
    explicit Plan(const PlanEdges& edges, float thinnest = 0.6f);

    void AddLines(const std::vector<PlanPlaces>& lines, double width, uint32_t color);
    // If one of them is inside of another one, it is cut out, unless they are for themselves.
    void AddAreas(const std::vector<PlanPlaces>& areas, uint32_t color, bool isUnion = false);
    // Left out if nobody could read it
    void AddLabel(const PlanLabel& label, uint32_t color);

    std::unique_ptr<PictureReader> Finish() { return std::move(m_page); }

private:
    D2D1_POINT_2F ToPoint(const PlanPlace& place) const noexcept;

    PlanPlace m_corner;
    double m_scale = 1;
    float m_thinnest = 0;
    Frame m_whole;
    std::unique_ptr<PrintedPage> m_page;
    Typesetter m_typesetter;
};

} // namespace lc
