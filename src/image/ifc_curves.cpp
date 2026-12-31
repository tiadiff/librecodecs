#include "pch.h"

#include "image/ifc_curves.h"

#include <algorithm>
#include <optional>

namespace lc::ifc
{

using namespace std::string_view_literals;
using step::Area;
using step::Facet;
using step::Frame;
using step::Vector;

namespace
{

constexpr int kDeepest = 12;

// --- Curves ---------------------------------------------------------------------------------------------------------

void MoveAll(Facet& points, const Frame& frame) noexcept
{
    std::ranges::for_each(points, [&](Vector& point) { point = frame.ToWorld(point); });
}

struct Oval
{
    Frame frame;
    double width = 0;
    double height = 0;

    double AngleOf(const Vector& point) const noexcept
    {
        const Vector local = frame.ToLocal(point);
        return std::atan2(local.y / height, local.x / width);
    }
};

std::optional<Oval> ReadOval(const File& file, const Entity& curve)
{
    if (curve.name != "IFCCIRCLE"sv && curve.name != "IFCELLIPSE"sv)
    {
        return std::nullopt;
    }
    const double width = std::abs(curve.Number(1));
    const double height = curve.name == "IFCCIRCLE"sv ? width : std::abs(curve.Number(2));
    return width > 0 && height > 0 ? std::optional(Oval{file.ReadFrame(curve.Id(0)), width, height}) : std::nullopt;
}

// Where a curve begins or ends: a point, or a number on it. There can be both.
struct Border
{
    std::optional<Vector> point;
    std::optional<double> number;
};

Border ReadBorder(const File& file, std::string_view list)
{
    Border border;
    for (const std::string_view each : step::Split(step::Inside(list)))
    {
        if (step::ToId(each) != 0)
        {
            border.point = file.ReadVector(step::ToId(each));
        }
        else if (each.starts_with("IFCPARAMETERVALUE"sv))
        {
            border.number = step::ToNumber(step::Inside(each));
        }
    }
    return border;
}

Facet ReadTrimmed(File& file, const Entity& curve, int depth)
{
    const Entity basis = file.Find(curve.Id(0));
    const Border begin = ReadBorder(file, curve[1]);
    const Border end = ReadBorder(file, curve[2]);
    const bool isForward = curve[3] != ".F."sv;
    if (const auto oval = ReadOval(file, basis))
    {
        const bool hasPoints = curve[4] == ".CARTESIAN."sv && begin.point && end.point;
        const auto angleOf = [&](const Border& border) {
            return border.number && !hasPoints ? file.ToRadians(*border.number)
                   : border.point              ? oval->AngleOf(*border.point)
                                               : 0;
        };
        const double from = angleOf(begin);
        double way = (angleOf(end) - from) * (isForward ? 1 : -1);
        way -= std::floor(way / step::kTurn) * step::kTurn;
        way = way < 1e-9 ? step::kTurn : way;
        Facet points = MakeArc(oval->width, oval->height, from, isForward ? way : -way);
        MoveAll(points, oval->frame);
        return points;
    }
    if (basis.name == "IFCLINE"sv)
    {
        const Vector origin = file.ReadVector(basis.Id(0));
        const Entity vector = file.Find(basis.Id(1));
        const Vector way = Normalize(file.ReadVector(vector.Id(0))) * vector.Number(1);
        const auto placeOf = [&](const Border& border) {
            return border.point ? *border.point : origin + way * border.number.value_or(0);
        };
        return {placeOf(begin), placeOf(end)};
    }
    return ReadCurve(file, curve.Id(0), depth + 1);
}

// The part of a circle through three points
Facet ArcThrough(const Vector& from, const Vector& over, const Vector& to)
{
    const Vector a = over - from;
    const Vector b = to - from;
    const Vector normal = Cross(a, b);
    const double size = Dot(normal, normal);
    if (size <= 1e-18 * Dot(a, a) * Dot(b, b))
    {
        return {from, over, to};
    }
    const Vector middle = from + (Cross(normal, a) * Dot(b, b) + Cross(b, normal) * Dot(a, a)) * (0.5 / size);
    Frame frame{.origin = middle, .x = Normalize(from - middle), .z = Normalize(normal)};
    frame.y = Cross(frame.z, frame.x);
    const Vector end = frame.ToLocal(to);
    const double angle = std::atan2(end.y, end.x);
    const double radius = Length(from - middle);
    Facet points = MakeArc(radius, radius, 0, angle > 0 ? angle : angle + step::kTurn);
    MoveAll(points, frame);
    return points;
}

Facet ReadIndexed(File& file, const Entity& curve)
{
    const Facet points = ReadPointList(file, curve.Id(0));
    const auto parts = step::Split(step::Inside(curve[1]));
    if (curve[1].empty() || curve[1] == "$"sv || parts.empty())
    {
        return points;
    }
    Facet result;
    for (const std::string_view part : parts)
    {
        // IFCARCINDEX((1,2,3)), for example
        Facet corners;
        for (const std::string_view each : step::Split(step::Inside(step::Inside(part))))
        {
            const double index = step::ToNumber(each);
            if (index >= 1 && index <= static_cast<double>(points.size()))
            {
                corners.push_back(points[static_cast<size_t>(index) - 1]);
            }
        }
        const bool isArc = step::NameOf(part) == "IFCARCINDEX"sv && corners.size() == 3;
        const Facet added = isArc ? ArcThrough(corners[0], corners[1], corners[2]) : std::move(corners);
        result.insert(result.end(), added.begin(), added.end());
    }
    return result;
}

Facet ReadComposite(File& file, const Entity& curve, int depth)
{
    Facet result;
    for (const uint32_t id : curve.Ids(0))
    {
        const Entity segment = file.Find(id);
        Facet points = ReadCurve(file, segment.Id(2), depth + 1);
        if (points.empty())
        {
            continue;
        }
        bool isForward = segment[1] != ".F."sv;
        if (!result.empty())
        {
            // Not everybody says the right thing.
            const double toBegin = Length(points.front() - result.back());
            const double toEnd = Length(points.back() - result.back());
            isForward = std::abs(toBegin - toEnd) > 1e-6 * (toBegin + toEnd) ? toBegin < toEnd : isForward;
        }
        if (!isForward)
        {
            std::ranges::reverse(points);
        }
        result.insert(result.end(), points.begin(), points.end());
    }
    return result;
}

Facet ReadSpline(File& file, const Entity& curve)
{
    const bool isRational = curve.name.starts_with("IFCRATIONAL"sv);
    const bool hasKnots = curve.name.ends_with("WITHKNOTS"sv);
    step::Curve spline{.kind = step::Curve::Kind::Spline};
    spline.knots.degree = static_cast<size_t>(std::clamp(curve.Number(0), 0.0, 100.0));
    const auto weights = step::Split(step::Inside(curve[hasKnots ? 8 : 5]));
    for (const uint32_t id : curve.Ids(1))
    {
        const size_t index = spline.controls.size();
        const double weight = isRational && index < weights.size() ? step::ToNumber(weights[index]) : 1;
        spline.controls.push_back({file.ReadVector(id) * weight, weight});
    }
    std::vector<double>& knots = spline.knots.values;
    const size_t degree = spline.knots.degree;
    const size_t count = spline.controls.size();
    if (degree == 0 || degree > step::Knots::kMostDegree || count <= degree)
    {
        return {};
    }
    if (hasKnots)
    {
        const auto times = step::Split(step::Inside(curve[5]));
        const auto values = step::Split(step::Inside(curve[6]));
        for (size_t i = 0; i < std::min(times.size(), values.size()) && knots.size() <= count + degree + 1; ++i)
        {
            const double each = std::clamp(step::ToNumber(times[i]), 0.0, 100.0);
            knots.insert(knots.end(), static_cast<size_t>(each), step::ToNumber(values[i]));
        }
    }
    else
    {
        // Those of older files are Bézier curves, one after the other.
        for (size_t i = 0; i < count + degree + 1; ++i)
        {
            knots.push_back(static_cast<double>((std::clamp<size_t>(i, 1, count + degree - 1) - 1) / degree));
        }
    }
    if (knots.size() != count + degree + 1 || !std::ranges::is_sorted(knots) || spline.End() <= spline.Begin())
    {
        return {};
    }
    const size_t steps = std::min<size_t>(spline.Steps(), 200);
    file.Work(uint64_t{steps} * degree * degree);
    Facet points;
    for (size_t i = 0; i <= steps; ++i)
    {
        const double share = static_cast<double>(i) / static_cast<double>(steps);
        points.push_back(spline.At(spline.Begin() + (spline.End() - spline.Begin()) * share));
    }
    return points;
}

// --- Areas ----------------------------------------------------------------------------------------------------------

// The corners of the usual pieces of steel
Facet MakeSteel(const Entity& profile)
{
    const auto at = [&](size_t index) { return std::abs(profile.Number(index)); };
    const std::string_view name = profile.name;
    if (name == "IFCISHAPEPROFILEDEF"sv || name == "IFCASYMMETRICISHAPEPROFILEDEF"sv)
    {
        const bool isUneven = name != "IFCISHAPEPROFILEDEF"sv;
        const double bottom = at(3) / 2;
        const double top = isUneven && at(8) > 0 ? at(8) / 2 : bottom;
        const double y = at(4) / 2;
        const double web = at(5) / 2;
        const double low = -y + at(6);
        const double high = y - (isUneven && at(9) > 0 ? at(9) : at(6));
        return {{-bottom, -y}, {bottom, -y}, {bottom, low}, {web, low},   {web, high}, {top, high},
                {top, y},      {-top, y},    {-top, high},  {-web, high}, {-web, low}, {-bottom, low}};
    }
    if (name == "IFCLSHAPEPROFILEDEF"sv)
    {
        const double y = at(3) / 2;
        const double x = at(4) > 0 ? at(4) / 2 : y;
        const double thickness = at(5);
        return {{-x, -y}, {x, -y}, {x, -y + thickness}, {-x + thickness, -y + thickness}, {-x + thickness, y}, {-x, y}};
    }
    if (name == "IFCTSHAPEPROFILEDEF"sv)
    {
        const double y = at(3) / 2;
        const double x = at(4) / 2;
        const double web = at(5) / 2;
        const double low = y - at(6);
        return {{-web, -y}, {web, -y}, {web, low}, {x, low}, {x, y}, {-x, y}, {-x, low}, {-web, low}};
    }
    if (name == "IFCUSHAPEPROFILEDEF"sv)
    {
        const double y = at(3) / 2;
        const double x = at(4) / 2;
        const double web = -x + at(5);
        const double flange = at(6);
        return {{-x, -y},          {x, -y},         {x, -y + flange}, {web, -y + flange},
                {web, y - flange}, {x, y - flange}, {x, y},           {-x, y}};
    }
    if (name == "IFCCSHAPEPROFILEDEF"sv)
    {
        const double y = at(3) / 2;
        const double x = at(4) / 2;
        const double wall = at(5);
        const double girth = std::max(at(6), wall);
        return {{-x, -y},
                {x, -y},
                {x, -y + girth},
                {x - wall, -y + girth},
                {x - wall, -y + wall},
                {-x + wall, -y + wall},
                {-x + wall, y - wall},
                {x - wall, y - wall},
                {x - wall, y - girth},
                {x, y - girth},
                {x, y},
                {-x, y}};
    }
    if (name == "IFCZSHAPEPROFILEDEF"sv)
    {
        const double y = at(3) / 2;
        const double web = at(5) / 2;
        const double x = at(4) - web;
        const double flange = at(6);
        return {{-web, -y}, {x, -y}, {x, -y + flange}, {web, -y + flange},
                {web, y},   {-x, y}, {-x, y - flange}, {-web, y - flange}};
    }
    if (name == "IFCTRAPEZIUMPROFILEDEF"sv)
    {
        const double x = at(3) / 2;
        const double y = at(5) / 2;
        const double left = -x + profile.Number(6);
        return {{-x, -y}, {x, -y}, {left + at(4), y}, {left, y}};
    }
    return {};
}

// Gives a line a width.
Facet Thicken(const Facet& line, double thickness)
{
    Facet left;
    Facet right;
    for (size_t i = 0; i < line.size(); ++i)
    {
        const Vector before = Normalize(line[i] - line[i > 0 ? i - 1 : 0]);
        const Vector after = Normalize(line[i + 1 < line.size() ? i + 1 : i] - line[i]);
        const Vector way = Normalize(before + after);
        const double share = Length(before) > 0 && Length(after) > 0 ? std::max(Dot(way, after), 0.2) : 1;
        const Vector across = Vector{-way.y, way.x, 0} * (thickness / 2 / share);
        left.push_back(line[i] + across);
        right.push_back(line[i] - across);
    }
    right.insert(right.end(), left.rbegin(), left.rend());
    return right;
}

} // namespace

std::vector<Vector> ReadPointList(File& file, uint32_t id)
{
    std::vector<Vector> points;
    const auto list = step::Split(step::Inside(file.Find(id)[0]));
    file.Work(100 * uint64_t{list.size()});
    std::ranges::transform(list, std::back_inserter(points), ToVector);
    return points;
}

Facet MakeArc(double width, double height, double begin, double way)
{
    constexpr double kStep = step::kTurn / 24;
    const double count = std::clamp(std::ceil(std::abs(way) / kStep - 1e-6), 1.0, 24.0);
    Facet points;
    for (double i = 0; i <= count; ++i)
    {
        const double angle = begin + way * i / count;
        points.push_back({width * std::cos(angle), height * std::sin(angle), 0});
    }
    return points;
}

Facet MakeRectangle(double width, double height, double radius)
{
    const double x = std::abs(width) / 2;
    const double y = std::abs(height) / 2;
    if (radius <= 0 || radius > std::min(x, y) * 1.0001)
    {
        return {{-x, -y}, {x, -y}, {x, y}, {-x, y}};
    }
    Facet outline;
    for (int corner = 0; corner < 4; ++corner)
    {
        const Vector middle = {corner == 0 || corner == 3 ? x - radius : radius - x,
                               corner < 2 ? y - radius : radius - y, 0};
        for (const Vector& each : MakeArc(radius, radius, corner * step::kTurn / 4, step::kTurn / 4))
        {
            outline.push_back(middle + each);
        }
    }
    return outline;
}

Facet ReadCurve(File& file, uint32_t id, int depth)
{
    file.Work(100);
    const Entity curve = file.Find(id);
    const std::string_view name = curve.name;
    if (depth > kDeepest)
    {
        return {};
    }
    if (name == "IFCPOLYLINE"sv)
    {
        Facet points;
        for (const uint32_t point : curve.Ids(0))
        {
            points.push_back(file.ReadVector(point));
        }
        return points;
    }
    if (const auto oval = ReadOval(file, curve))
    {
        Facet points = MakeArc(oval->width, oval->height, 0, step::kTurn);
        MoveAll(points, oval->frame);
        return points;
    }
    if (name == "IFCTRIMMEDCURVE"sv)
    {
        return ReadTrimmed(file, curve, depth);
    }
    if (name == "IFCCOMPOSITECURVE"sv || name == "IFC2DCOMPOSITECURVE"sv || name == "IFCCOMPOSITECURVEONSURFACE"sv ||
        name == "IFCBOUNDARYCURVE"sv || name == "IFCOUTERBOUNDARYCURVE"sv)
    {
        return ReadComposite(file, curve, depth);
    }
    if (name == "IFCINDEXEDPOLYCURVE"sv)
    {
        return ReadIndexed(file, curve);
    }
    if (name.ends_with("CURVEWITHKNOTS"sv) || name.ends_with("BEZIERCURVE"sv))
    {
        return ReadSpline(file, curve);
    }
    if (name.starts_with("IFCOFFSETCURVE"sv) || name.ends_with("SURFACECURVE"sv) || name == "IFCSEAMCURVE"sv ||
        name == "IFCINTERSECTIONCURVE"sv)
    {
        return ReadCurve(file, curve.Id(0), depth + 1);
    }
    return {};
}

Profile ReadProfile(File& file, uint32_t id, int depth)
{
    file.Work(100);
    Profile result;
    const Entity profile = file.Find(id);
    const std::string_view name = profile.name;
    if (depth > kDeepest)
    {
        return result;
    }
    Area area;
    const auto addHole = [&](Facet&& hole) { area.holes.push_back(std::move(hole)); };
    // Those with names have a place of their own after their names.
    Frame place =
        file.Find(profile.Id(2)).name.starts_with("IFCAXIS2PLACEMENT"sv) ? file.ReadFrame(profile.Id(2)) : Frame();
    if (name == "IFCRECTANGLEPROFILEDEF"sv || name == "IFCROUNDEDRECTANGLEPROFILEDEF"sv)
    {
        area.outline = MakeRectangle(profile.Number(3), profile.Number(4), profile.Number(5));
    }
    else if (name == "IFCRECTANGLEHOLLOWPROFILEDEF"sv)
    {
        const double wall = 2 * std::abs(profile.Number(5));
        area.outline = MakeRectangle(profile.Number(3), profile.Number(4), profile.Number(7));
        if (profile.Number(3) > wall && profile.Number(4) > wall)
        {
            addHole(MakeRectangle(profile.Number(3) - wall, profile.Number(4) - wall, profile.Number(6)));
        }
    }
    else if (name == "IFCCIRCLEPROFILEDEF"sv || name == "IFCCIRCLEHOLLOWPROFILEDEF"sv)
    {
        const double radius = std::abs(profile.Number(3));
        const double inner = radius - std::abs(profile.Number(4));
        area.outline = MakeArc(radius, radius, 0, step::kTurn);
        if (name == "IFCCIRCLEHOLLOWPROFILEDEF"sv && inner > 0)
        {
            addHole(MakeArc(inner, inner, 0, step::kTurn));
        }
    }
    else if (name == "IFCELLIPSEPROFILEDEF"sv)
    {
        area.outline = MakeArc(std::abs(profile.Number(3)), std::abs(profile.Number(4)), 0, step::kTurn);
    }
    else if (name == "IFCARBITRARYCLOSEDPROFILEDEF"sv || name == "IFCARBITRARYPROFILEDEFWITHVOIDS"sv)
    {
        area.outline = ReadCurve(file, profile.Id(2), depth + 1);
        for (const uint32_t hole : profile.Ids(3))
        {
            addHole(ReadCurve(file, hole, depth + 1));
        }
        place = {};
    }
    else if (name == "IFCARBITRARYOPENPROFILEDEF"sv)
    {
        result.lines.push_back(ReadCurve(file, profile.Id(2), depth + 1));
        return result;
    }
    else if (name == "IFCCENTERLINEPROFILEDEF"sv)
    {
        area.outline = Thicken(ReadCurve(file, profile.Id(2), depth + 1), std::abs(profile.Number(3)));
        place = {};
    }
    else if (name == "IFCCOMPOSITEPROFILEDEF"sv)
    {
        for (const uint32_t part : profile.Ids(2))
        {
            Profile added = ReadProfile(file, part, depth + 1);
            std::ranges::move(added.areas, std::back_inserter(result.areas));
            std::ranges::move(added.lines, std::back_inserter(result.lines));
        }
        return result;
    }
    else if (name == "IFCDERIVEDPROFILEDEF"sv || name == "IFCMIRROREDPROFILEDEF"sv)
    {
        const bool isMirrored = name == "IFCMIRROREDPROFILEDEF"sv;
        const Frame change = isMirrored ? Frame{.x = {-1, 0, 0}} : file.ReadOperator(profile.Id(3));
        result = ReadProfile(file, profile.Id(2), depth + 1);
        for (Area& each : result.areas)
        {
            MoveAll(each.outline, change);
            std::ranges::for_each(each.holes, [&](Facet& hole) { MoveAll(hole, change); });
        }
        std::ranges::for_each(result.lines, [&](Facet& line) { MoveAll(line, change); });
        return result;
    }
    else
    {
        area.outline = MakeSteel(profile);
    }
    MoveAll(area.outline, place);
    CleanUp(area.outline);
    for (Facet& hole : area.holes)
    {
        MoveAll(hole, place);
        CleanUp(hole);
    }
    std::erase_if(area.holes, [](const Facet& hole) { return hole.empty(); });
    if (!area.outline.empty())
    {
        result.areas.push_back(std::move(area));
    }
    return result;
}

} // namespace lc::ifc
