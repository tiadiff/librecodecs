#include "pch.h"

#include "electronics/circuit.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

constexpr double kUsualHeight = 1.27;

PlanPlace PlaceOf(const Brackets& item, size_t first = 0) noexcept
{
    return {item.Number(first), item.Number(first + 1)};
}

PlanPlaces ReadPlaces(const Brackets& item)
{
    PlanPlaces places;
    for (const Brackets& place : item.Find("pts").Items())
    {
        places.push_back(PlaceOf(place));
    }
    return places;
}

bool IsHidden(const Brackets& item) noexcept
{
    const Brackets& effects = item.Find("effects");
    const auto isSet = [](const Brackets& hide) { return !hide.IsNothing() && hide[0] != "no"sv; };
    return item.Has("hide"sv) || effects.Has("hide"sv) || isSet(item.Find("hide")) || isSet(effects.Find("hide"));
}

// How a part of the library is turned on this sheet. There, y goes up.
struct Turn
{
    double angle = 0;
    bool isUpsideDown = false; // after it was turned
    bool isMirrored = false;
    PlanPlace middle;

    PlanPlace operator()(const PlanPlace& place) const noexcept
    {
        const PlanPlace turned = PlanTurn::By(angle)({place.x, -place.y});
        return {middle.x + (isMirrored ? -turned.x : turned.x), middle.y + (isUpsideDown ? -turned.y : turned.y)};
    }
    PlanPlaces operator()(PlanPlaces places) const
    {
        std::ranges::for_each(places, [&](PlanPlace& place) { place = (*this)(place); });
        return places;
    }
};

class CircuitReader
{
public:
    std::unique_ptr<PictureReader> Read(const Brackets& root)
    {
        for (const Brackets& symbol : root.Find("lib_symbols").Items())
        {
            m_parts[symbol[0]] = &symbol;
        }
        for (const Brackets& item : root.Items())
        {
            ReadThing(item);
        }
        return m_circuit.Finish();
    }

private:
    void ReadThing(const Brackets& item)
    {
        const std::string_view name = item.Name();
        if (name == "wire"sv)
        {
            m_circuit.AddLine(ReadPlaces(item), kWireInk);
        }
        else if (name == "bus"sv)
        {
            constexpr double kWide = 0.5;
            m_circuit.AddLine(ReadPlaces(item), kBusInk, kWide);
        }
        else if (name == "bus_entry"sv)
        {
            const PlanPlace at = PlaceOf(item.Find("at"));
            const PlanPlace size = PlaceOf(item.Find("size"));
            m_circuit.AddLine({at, {at.x + size.x, at.y + size.y}}, kWireInk);
        }
        else if (name == "junction"sv)
        {
            constexpr double kDot = 0.9;
            m_circuit.AddLine({PlaceOf(item.Find("at"))}, kWireInk, kDot);
        }
        else if (name == "no_connect"sv)
        {
            constexpr double kHalf = 0.6;
            const PlanPlace at = PlaceOf(item.Find("at"));
            m_circuit.AddLine({{at.x - kHalf, at.y - kHalf}, {at.x + kHalf, at.y + kHalf}}, kBusInk);
            m_circuit.AddLine({{at.x + kHalf, at.y - kHalf}, {at.x - kHalf, at.y + kHalf}}, kBusInk);
        }
        else if (name == "text"sv || name == "label"sv || name == "hierarchical_label"sv || name == "netclass_flag"sv)
        {
            AddLabel(item, item[0], name == "text"sv ? kNoteInk : name == "label"sv ? kLabelInk : 0xff725600);
        }
        else if (name == "global_label"sv)
        {
            AddGlobalLabel(item);
        }
        else if (name == "symbol"sv)
        {
            ReadPart(item);
        }
        else if (name == "sheet"sv)
        {
            const PlanPlace at = PlaceOf(item.Find("at"));
            const PlanPlace size = PlaceOf(item.Find("size"));
            const PlanPlaces frame = {
                at, {at.x + size.x, at.y}, {at.x + size.x, at.y + size.y}, {at.x, at.y + size.y}, at};
            m_circuit.AddArea(frame, 0xfffff8ec);
            m_circuit.AddLine(frame, kPartInk, 0.25);
            for (const Brackets& each : item.Items())
            {
                if (each.Name() == "property"sv && !IsHidden(each))
                {
                    AddLabel(each, each[1], kNameInk);
                }
                else if (each.Name() == "pin"sv)
                {
                    AddLabel(each, each[0], kPartInk);
                }
            }
        }
        else
        {
            AddShape(item, Turn(), kNoteInk, true);
        }
    }

    void AddLabel(const Brackets& item, std::string_view text, uint32_t color, bool isTurned = false)
    {
        const Brackets& at = item.Find("at");
        const Brackets& effects = item.Find("effects");
        const Brackets& justify = effects.Find("justify");
        // One that belongs to a part is turned together with it.
        const double angle = at.Number(2) + (isTurned ? 90 : 0);
        m_circuit.AddLabel({.text = FromQuotes(text),
                            .place = PlaceOf(at),
                            .height = effects.Find("font").Find("size").Number(0, kUsualHeight),
                            .angle = angle,
                            .across = justify.Has("left"sv)    ? Side::Left
                                      : justify.Has("right"sv) ? Side::Right
                                                               : Side::Middle,
                            .down = justify.Has("top"sv)      ? Side::Left
                                    : justify.Has("bottom"sv) ? Side::Right
                                                              : Side::Middle},
                           color);
    }

    // It stands in an arrow.
    void AddGlobalLabel(const Brackets& item)
    {
        const Brackets& at = item.Find("at");
        const double height = item.Find("effects").Find("font").Find("size").Number(0, kUsualHeight);
        const double length = (static_cast<double>(item[0].size()) * 0.95 + 1) * height;
        const PlanTurn turn = PlanTurn::By(at.Number(2), PlaceOf(at));
        const double half = height * 0.9;
        const PlanPlaces frame = turn(
            PlanPlaces{{0, 0}, {half, -half}, {half + length, -half}, {half + length, half}, {half, half}, {0, 0}});
        m_circuit.AddLine(frame, kPartInk);
        m_circuit.AddLabel({.text = FromQuotes(item[0]),
                            .place = turn(PlanPlace{half + length / 2, 0}),
                            .height = height,
                            .angle = at.Number(2)},
                           kPartInk);
    }

    void ReadPart(const Brackets& item)
    {
        const std::string_view own = item.Find("lib_name")[0];
        const auto found = m_parts.find(own.empty() ? item.Find("lib_id")[0] : own);
        const Brackets& at = item.Find("at");
        const std::string_view mirror = item.Find("mirror")[0];
        const Turn turn = {at.Number(2), mirror == "x"sv, mirror == "y"sv, PlaceOf(at)};
        if (found != m_parts.end())
        {
            const Brackets* part = found->second;
            const auto parent = m_parts.find(part->Find("extends")[0]);
            const auto unit = static_cast<int>(item.Find("unit").Number(0, 1));
            const int kind = static_cast<int>(item.Find("body_style").Number(0, item.Find("convert").Number(0, 1)));
            DrawPart(parent != m_parts.end() ? *parent->second : *part, turn, unit, kind);
        }
        for (const Brackets& each : item.Items())
        {
            if (each.Name() == "property"sv && !IsHidden(each))
            {
                AddLabel(each, each[1], kNameInk, std::abs(std::fmod(turn.angle, 180)) > 45);
            }
        }
    }

    // A part can consist of several units, and every one of them can be drawn in two ways. The number 0 stands for all.
    void DrawPart(const Brackets& part, const Turn& turn, int unit, int kind)
    {
        const auto isWanted = [&](std::string_view name) {
            const size_t second = name.rfind('_');
            const size_t first = second == name.npos || second == 0 ? name.npos : name.rfind('_', second - 1);
            if (first == name.npos)
            {
                return false;
            }
            int ownUnit = 0;
            int ownKind = 0;
            std::from_chars(name.data() + first + 1, name.data() + second, ownUnit);
            std::from_chars(name.data() + second + 1, name.data() + name.size(), ownKind);
            return (ownUnit == 0 || ownUnit == unit) && (ownKind == 0 || ownKind == kind);
        };
        const bool hasNames = !IsHidden(part.Find("pin_names"));
        for (const bool isPin : {false, true})
        {
            for (const Brackets& each : part.Items())
            {
                if (each.Name() != "symbol"sv || !isWanted(each[0]))
                {
                    continue;
                }
                for (const Brackets& item : each.Items())
                {
                    if (item.Name() == "pin"sv && isPin)
                    {
                        DrawPin(item, turn, hasNames, part.Find("pin_names").Find("offset").Number(0, 0.5));
                    }
                    else if (item.Name() != "pin"sv && !isPin)
                    {
                        AddShape(item, turn, kPartInk, false);
                    }
                }
            }
        }
    }

    void DrawPin(const Brackets& pin, const Turn& turn, bool hasName, double offset)
    {
        if (IsHidden(pin))
        {
            return;
        }
        const Brackets& at = pin.Find("at");
        const PlanPlace end = PlaceOf(at);
        const double angle = at.Number(2);
        const double length = pin.Find("length").Number(0, 2.54);
        const PlanTurn along = PlanTurn::By(-angle); // y goes up.
        const PlanPlace inside = along(PlanPlace{length, 0});
        m_circuit.AddLine({turn(end), turn({end.x + inside.x, end.y + inside.y})}, kPartInk);
        const Brackets& name = pin.Find("name");
        if (hasName && name[0] != "~"sv && !name[0].empty() && offset > 0)
        {
            const PlanPlace beside = along(PlanPlace{length + offset, 0});
            const PlanPlace from = turn({end.x + inside.x, end.y + inside.y});
            const PlanPlace to = turn({end.x + beside.x, end.y + beside.y});
            const bool isUpright = std::abs(to.y - from.y) > std::abs(to.x - from.x);
            const bool isBackwards = isUpright ? to.y > from.y : to.x < from.x;
            m_circuit.AddLabel({.text = FromQuotes(name[0]),
                                .place = to,
                                .height = name.Find("effects").Find("font").Find("size").Number(0, kUsualHeight),
                                .angle = isUpright ? 90.0 : 0.0,
                                .across = isBackwards ? Side::Right : Side::Left},
                               kNameInk);
        }
    }

    // Lines and areas of a part, or of somebody who has drawn something beside the circuit
    void AddShape(const Brackets& item, const Turn& turn, uint32_t usual, bool isOnSheet)
    {
        const std::string_view name = item.Name();
        const auto place = [&](const PlanPlace& at) { return isOnSheet ? at : turn(at); };
        const auto placeAll = [&](PlanPlaces places) { return isOnSheet ? places : turn(std::move(places)); };
        const PlanPlace start = PlaceOf(item.Find("start"));
        const PlanPlace end = PlaceOf(item.Find("end"));
        PlanPlaces places;
        if (name == "polyline"sv)
        {
            places = placeAll(ReadPlaces(item));
        }
        else if (name == "rectangle"sv)
        {
            places = placeAll({start, {end.x, start.y}, end, {start.x, end.y}, start});
        }
        else if (name == "circle"sv)
        {
            places = MakeCircle(place(PlaceOf(item.Find("center"))), item.Find("radius").Number(0, 1));
        }
        else if (name == "arc"sv)
        {
            const Brackets& middle = item.Find("mid");
            places =
                middle.IsNothing() ? placeAll({start, end}) : MakeArc(place(start), place(PlaceOf(middle)), place(end));
        }
        else if (name == "bezier"sv)
        {
            places = MakeCurve(placeAll(ReadPlaces(item)));
        }
        else if (name == "text"sv && !isOnSheet)
        {
            m_circuit.AddLabel({.text = FromQuotes(item[0]),
                                .place = turn(PlaceOf(item.Find("at"))),
                                .height = item.Find("effects").Find("font").Find("size").Number(0, kUsualHeight),
                                .angle = item.Find("at").Number(2) / 10 + turn.angle},
                               usual);
            return;
        }
        const std::string_view fill = item.Find("fill").Find("type")[0];
        if (!places.empty() && (fill == "background"sv || fill == "outline"sv))
        {
            m_circuit.AddArea(places, fill == "outline"sv ? usual : kPartPaper);
        }
        m_circuit.AddLine(std::move(places), usual, item.Find("stroke").Find("width").Number(0));
    }

    std::map<std::string_view, const Brackets*> m_parts;
    Circuit m_circuit;
};

} // namespace

std::unique_ptr<PictureReader> DrawKicadCircuit(const Brackets& root)
{
    return CircuitReader().Read(root);
}

} // namespace lc
