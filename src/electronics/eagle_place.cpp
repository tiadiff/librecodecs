#include "pch.h"

#include "electronics/eagle_place.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

PlanPlaces MakeWire(const PlanPlace& from, const PlanPlace& to, double curve)
{
    constexpr double kStraight = 0.5;
    if (std::abs(curve) < kStraight || std::abs(curve) > 359.5)
    {
        return {from, to};
    }
    const double half = curve * std::numbers::pi / 360;
    const double x = (to.x - from.x) / 2;
    const double y = (to.y - from.y) / 2;
    const double away = 1 / std::tan(half);
    const PlanPlace middle = {from.x + x + y * away, from.y + y - x * away};
    const double radius = std::hypot(from.x - middle.x, from.y - middle.y);
    const double begin = std::atan2(middle.y - from.y, from.x - middle.x) * 180 / std::numbers::pi;
    PlanPlaces places = MakeArc(middle, radius, begin, begin + curve);
    places.front() = from;
    places.back() = to;
    return places;
}

} // namespace

EagleRotation RotationOfEagle(const Xml& item) noexcept
{
    const std::string_view text = item["rot"];
    const size_t begin = text.find('R');
    EagleRotation rotation{.isMirrored = text.find('M') != text.npos};
    if (begin != text.npos)
    {
        std::from_chars(text.data() + begin + 1, text.data() + text.size(), rotation.angle);
        rotation.angle = std::isfinite(rotation.angle) ? rotation.angle : 0;
    }
    return rotation;
}

double NumberOfEagle(const Xml& item, std::string_view attribute, double usual) noexcept
{
    const std::string_view text = item[attribute];
    double number = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

PlanPlace PlaceOfEagle(const Xml& item, std::string_view x, std::string_view y) noexcept
{
    return {NumberOfEagle(item, x), -NumberOfEagle(item, y)};
}

PlanPlaces MakeEagleWire(const Xml& wire)
{
    return MakeWire(PlaceOfEagle(wire, "x1", "y1"), PlaceOfEagle(wire, "x2", "y2"), NumberOfEagle(wire, "curve"));
}

PlanPlaces MakeEagleRectangle(const Xml& rectangle)
{
    const PlanPlace one = PlaceOfEagle(rectangle, "x1", "y1");
    const PlanPlace other = PlaceOfEagle(rectangle, "x2", "y2");
    const double x = (other.x - one.x) / 2;
    const double y = (other.y - one.y) / 2;
    return PlanTurn::By(RotationOfEagle(rectangle).angle,
                        {one.x + x, one.y + y})(PlanPlaces{{-x, -y}, {x, -y}, {x, y}, {-x, y}});
}

PlanPlaces ReadEaglePolygon(const Xml& polygon)
{
    std::vector<const Xml*> corners;
    for (const Xml& item : polygon.Items())
    {
        if (item.Name() == "vertex"sv)
        {
            corners.push_back(&item);
        }
    }
    PlanPlaces places;
    for (size_t i = 0; i < corners.size(); ++i)
    {
        const Xml& next = *corners[(i + 1) % corners.size()];
        const PlanPlaces side =
            MakeWire(PlaceOfEagle(*corners[i]), PlaceOfEagle(next), NumberOfEagle(*corners[i], "curve"));
        places.insert(places.end(), side.begin(), side.end());
    }
    return places;
}

PlanLabel MakeEagleLabel(const Xml& item, std::wstring text, const PlanTurn& turn, const EagleRotation& rotation)
{
    const EagleRotation own = RotationOfEagle(item);
    const std::string_view align = item["align"];
    const Side usual = align.empty() ? Side::Left : Side::Middle;
    const Side across = align.ends_with("left"sv) ? Side::Left : align.ends_with("right"sv) ? Side::Right : usual;
    // It stays readable when the part is mirrored, but then it goes to the other side.
    const bool isOther = own.isMirrored != rotation.isMirrored && across != Side::Middle;
    return {.text = std::move(text),
            .place = turn(PlaceOfEagle(item)),
            .height = NumberOfEagle(item, "size", 1),
            .angle = own.angle + rotation.angle,
            .across = !isOther               ? across
                      : across == Side::Left ? Side::Right
                                             : Side::Left,
            .down = align.starts_with("top"sv)      ? Side::Left
                    : align.starts_with("center"sv) ? Side::Middle
                                                    : Side::Right};
}

} // namespace lc
