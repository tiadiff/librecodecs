#include "pch.h"

#include "electronics/kicad_file.h"
#include "common/brackets.h"
#include "electronics/board.h"
#include "electronics/circuit.h"
#include "office/bytes.h"

#include <algorithm>
#include <cmath>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Layer = Board::Layer;

PlanPlace PlaceOf(const Brackets& item, size_t first = 0) noexcept
{
    return {item.Number(first), item.Number(first + 1)};
}

PlanPlaces ReadPlaces(const Brackets& list)
{
    PlanPlaces places;
    for (const Brackets& item : list.Items())
    {
        if (item.Name() == "xy"sv)
        {
            places.push_back(PlaceOf(item));
        }
        else if (item.Name() == "arc"sv)
        {
            const PlanPlaces arc =
                MakeArc(PlaceOf(item.Find("start")), PlaceOf(item.Find("mid")), PlaceOf(item.Find("end")));
            places.insert(places.end(), arc.begin(), arc.end());
        }
    }
    return places;
}

// A board as it is seen from above. What is on its other side is not there.
class BoardReader
{
public:
    std::unique_ptr<PictureReader> Read(const Brackets& root)
    {
        for (const Brackets& item : root.Items())
        {
            const std::string_view name = item.Name();
            if (name.starts_with("gr_"sv))
            {
                ReadShape(item, name.substr(3), {});
            }
            else if (name == "footprint"sv || name == "module"sv)
            {
                ReadPart(item);
            }
            else if (name == "segment"sv || name == "arc"sv)
            {
                ReadTrack(item);
            }
            else if (name == "via"sv)
            {
                const PlanPlace place = PlaceOf(item.Find("at"));
                const double drill = item.Find("drill").Number(0, 0.4);
                m_board.AddLine(Layer::Copper, {place}, item.Find("size").Number(0, 0.8));
                m_board.AddHole(place, drill, drill);
            }
            else if (name == "zone"sv)
            {
                ReadZone(item);
            }
        }
        return m_board.Finish();
    }

private:
    // Where something is drawn. Nothing if nobody sees it from above.
    static std::optional<Layer> LayerOf(std::string_view name) noexcept
    {
        return name == "F.Cu"sv                                  ? std::optional(Layer::Copper)
               : name == "F.SilkS"sv || name == "F.Silkscreen"sv ? std::optional(Layer::Print)
                                                                 : std::nullopt;
    }

    static double WidthOf(const Brackets& item) noexcept
    {
        const double older = item.Find("width").Number(0, 0.12);
        return item.Find("stroke").Find("width").Number(0, older);
    }

    static bool IsHidden(const Brackets& item) noexcept
    {
        const Brackets& hide = item.Find("hide");
        const Brackets& effects = item.Find("effects");
        return item.Has("hide"sv) || (!hide.IsNothing() && hide[0] != "no"sv) || effects.Has("hide"sv) ||
               (!effects.Find("hide").IsNothing() && effects.Find("hide")[0] != "no"sv);
    }

    void ReadShape(const Brackets& item, std::string_view kind, const PlanTurn& turn)
    {
        const std::string_view name = item.Find("layer")[0];
        const bool isEdge = name == "Edge.Cuts"sv;
        const std::optional<Layer> layer = LayerOf(name);
        if (!isEdge && !layer)
        {
            return;
        }
        if (kind == "text"sv)
        {
            AddLabel(item, item[item[0] == "reference"sv || item[0] == "value"sv || item[0] == "user"sv ? 1 : 0], turn,
                     0);
            return;
        }
        const PlanPlace start = PlaceOf(item.Find("start"));
        const PlanPlace end = PlaceOf(item.Find("end"));
        PlanPlaces places;
        bool isClosed = false;
        if (kind == "line"sv)
        {
            places = {start, end};
        }
        else if (kind == "arc"sv)
        {
            // Older versions name the middle of the circle, where the arc begins, and how far it goes.
            const Brackets& middle = item.Find("mid");
            const double begin = std::atan2(start.y - end.y, end.x - start.x) * 180 / 3.14159265358979;
            places = middle.IsNothing() ? MakeArc(start, std::hypot(end.x - start.x, end.y - start.y), begin,
                                                  begin - item.Find("angle").Number(0, 90))
                                        : MakeArc(start, PlaceOf(middle), end);
        }
        else if (kind == "circle"sv)
        {
            const PlanPlace middle = PlaceOf(item.Find("center"));
            places = MakeCircle(middle, std::hypot(end.x - middle.x, end.y - middle.y));
            isClosed = true;
        }
        else if (kind == "rect"sv)
        {
            places = {start, {end.x, start.y}, end, {start.x, end.y}, start};
            isClosed = true;
        }
        else if (kind == "poly"sv)
        {
            places = ReadPlaces(item.Find("pts"));
            if (!places.empty())
            {
                places.push_back(places.front());
            }
            isClosed = true;
        }
        else if (kind == "curve"sv)
        {
            places = MakeCurve(ReadPlaces(item.Find("pts")));
        }
        places = turn(std::move(places));
        if (isEdge)
        {
            m_board.AddEdge(std::move(places));
            return;
        }
        const std::string_view fill = item.Find("fill")[0];
        const bool isFilled = isClosed && (fill == "solid"sv || fill == "yes"sv || (kind == "poly"sv && fill.empty()));
        m_board.AddLine(*layer, places, WidthOf(item));
        if (isFilled)
        {
            m_board.AddArea(*layer, places);
        }
    }

    void ReadTrack(const Brackets& item)
    {
        if (item.Find("layer")[0] != "F.Cu"sv)
        {
            return;
        }
        const PlanPlace start = PlaceOf(item.Find("start"));
        const PlanPlace end = PlaceOf(item.Find("end"));
        const Brackets& middle = item.Find("mid");
        m_board.AddLine(Layer::Copper,
                        middle.IsNothing() ? PlanPlaces{start, end} : MakeArc(start, PlaceOf(middle), end),
                        item.Find("width").Number(0, 0.2));
    }

    void ReadZone(const Brackets& zone)
    {
        const std::string_view usual = zone.Find("layer")[0];
        for (const Brackets& item : zone.Items())
        {
            const std::string_view own = item.Find("layer")[0];
            if (item.Name() == "filled_polygon"sv && (own.empty() ? usual : own) == "F.Cu"sv)
            {
                m_board.AddArea(Layer::Copper, ReadPlaces(item.Find("pts")));
            }
        }
    }

    void ReadPart(const Brackets& part)
    {
        const Brackets& at = part.Find("at");
        const double angle = at.Number(2);
        const PlanTurn turn = PlanTurn::By(angle, PlaceOf(at));
        m_reference = {};
        for (const Brackets& item : part.Items())
        {
            const bool isNew = item.Name() == "property"sv && item[0] == "Reference"sv;
            const bool isOld = item.Name() == "fp_text"sv && item[0] == "reference"sv;
            m_reference = isNew || isOld ? item[1] : m_reference;
        }
        for (const Brackets& item : part.Items())
        {
            const std::string_view name = item.Name();
            if (name.starts_with("fp_"sv))
            {
                ReadShape(item, name.substr(3), turn);
            }
            else if (name == "property"sv && LayerOf(item.Find("layer")[0]) == Layer::Print)
            {
                AddLabel(item, item[1], turn, 0);
            }
            else if (name == "pad"sv)
            {
                ReadPad(item, turn);
            }
        }
    }

    void AddLabel(const Brackets& item, std::string_view text, const PlanTurn& turn, double angle)
    {
        const Brackets& at = item.Find("at");
        const Brackets& effects = item.Find("effects");
        const Brackets& justify = effects.Find("justify");
        if (IsHidden(item) || LayerOf(item.Find("layer")[0]) != Layer::Print || justify.Has("mirror"sv))
        {
            return;
        }
        text = text == "%R"sv || text == "${REFERENCE}"sv ? m_reference : text;
        const Brackets& size = effects.Find("font").Find("size");
        m_board.AddLabel({.text = FromQuotes(text),
                          .place = turn(PlaceOf(at)),
                          .height = size.Number(0, 1),
                          .angle = at.Number(2) + angle,
                          .across = justify.Has("left"sv)    ? Side::Left
                                    : justify.Has("right"sv) ? Side::Right
                                                             : Side::Middle,
                          .down = justify.Has("top"sv)      ? Side::Left
                                  : justify.Has("bottom"sv) ? Side::Right
                                                            : Side::Middle});
    }

    void ReadPad(const Brackets& pad, const PlanTurn& turn)
    {
        const Brackets& at = pad.Find("at");
        const Brackets& size = pad.Find("size");
        const Brackets& layers = pad.Find("layers");
        const std::string_view shape = pad[2];
        const PlanPlace middle = turn(PlaceOf(at));
        const double angle = at.Number(2);
        const double width = size.Number(0);
        const double height = size.Number(1, width);
        const Brackets& drill = pad.Find("drill");
        const bool isOval = drill[0] == "oval"sv;
        const double holeWidth = drill.Number(isOval ? 1 : 0);
        const double holeHeight = isOval ? drill.Number(2, holeWidth) : holeWidth;
        const PlanPlace offset = PlaceOf(drill.Find("offset"));
        const PlanTurn own = PlanTurn::By(angle, middle);
        const bool isAbove = std::ranges::any_of(std::array{"F.Cu"sv, "*.Cu"sv, "F&B.Cu"sv},
                                                 [&](std::string_view name) { return layers.Has(name); });
        // Without a hole in the green, it stays below it.
        const bool isOpen = layers.Has("F.Mask"sv) || layers.Has("*.Mask"sv);
        if (isAbove && width > 0 && height > 0 && pad[1] != "np_thru_hole"sv)
        {
            const Layer layer = isOpen ? Layer::Pad : Layer::Copper;
            const auto place = [&](double x, double y) { return own({offset.x + x, offset.y + y}); };
            if (shape == "circle"sv || shape == "oval"sv)
            {
                const double half = (std::max(width, height) - std::min(width, height)) / 2;
                const double x = width > height ? half : 0;
                const double y = width > height ? 0 : half;
                m_board.AddLine(layer, {place(-x, -y), place(x, y)}, std::min(width, height));
            }
            else
            {
                const double share = shape == "roundrect"sv ? pad.Find("roundrect_rratio").Number(0, 0.25) : 0;
                const double round = std::clamp(share, 0.0, 0.5) * std::min(width, height);
                const double x = width / 2 - round;
                const double y = height / 2 - round;
                const double slant = pad.Find("rect_delta").Number(0) / 2;
                const double other = pad.Find("rect_delta").Number(1) / 2;
                const PlanPlaces corners = {place(-x + other, -y - slant), place(x - other, -y + slant),
                                            place(x + other, y - slant), place(-x - other, y + slant)};
                m_board.AddArea(layer, corners);
                if (round > 0)
                {
                    m_board.AddLine(layer, {corners[0], corners[1], corners[2], corners[3], corners[0]}, 2 * round);
                }
            }
            for (const Brackets& item : pad.Find("primitives").Items())
            {
                if (item.Name() == "gr_poly"sv)
                {
                    m_board.AddArea(layer, own(ReadPlaces(item.Find("pts"))));
                }
            }
        }
        m_board.AddHole(middle, holeWidth, holeHeight, angle);
    }

    Board m_board;
    std::string_view m_reference; // how the part is called on this board
};

std::string_view ToText(std::span<const uint8_t> data) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    text.remove_prefix(std::min(text.find_first_not_of(" \t\r\n\xef\xbb\xbf"), text.size()));
    return text;
}

} // namespace

bool IsKicadFile(std::span<const uint8_t> beginning) noexcept
{
    return ToText(beginning).starts_with("(kicad_pcb"sv) || ToText(beginning).starts_with("(kicad_sch"sv);
}

std::unique_ptr<PictureReader> OpenKicadFile(const std::vector<uint8_t>& file)
{
    const Brackets root = Brackets::Parse(ToText(file));
    return root.Name() == "kicad_sch"sv ? DrawKicadCircuit(root) : BoardReader().Read(root);
}

} // namespace lc
