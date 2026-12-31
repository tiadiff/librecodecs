#include "pch.h"

#include "electronics/circuit.h"
#include "electronics/eagle_place.h"
#include "office/bytes.h"

#include <algorithm>
#include <map>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

class CircuitReader
{
public:
    explicit CircuitReader(const Xml& circuit)
    {
        for (const Xml& library : circuit.Find("libraries").Items())
        {
            Library& own = m_libraries[NameOf(library["name"], library["urn"])];
            for (const Xml& symbol : library.Find("symbols").Items())
            {
                own.symbols[symbol["name"]] = &symbol;
            }
            for (const Xml& set : library.Find("devicesets").Items())
            {
                own.sets[set["name"]] = &set;
            }
        }
        for (const Xml& part : circuit.Find("parts").Items())
        {
            m_parts[part["name"]] = &part;
        }
    }

    std::unique_ptr<PictureReader> Read(const Xml& sheet)
    {
        for (const Xml& item : sheet.Find("plain").Items())
        {
            ReadThing(item, {}, {}, nullptr);
        }
        for (const Xml& instance : sheet.Find("instances").Items())
        {
            ReadPart(instance);
        }
        for (const std::string_view kind : {"busses"sv, "nets"sv})
        {
            for (const Xml& net : sheet.Find(kind).Items())
            {
                for (const Xml& segment : net.Items())
                {
                    std::ranges::for_each(segment.Items(), [&](const Xml& item) { ReadThing(item, {}, {}, &net); });
                }
            }
        }
        return m_circuit.Finish();
    }

private:
    struct Library
    {
        std::map<std::string_view, const Xml*> symbols;
        std::map<std::string_view, const Xml*> sets; // Each of them says which symbols belong to a part.
    };

    static std::string NameOf(std::string_view name, std::string_view number)
    {
        return std::string(name) + '\n' + std::string(number); // The same library can be there in several versions.
    }

    static uint32_t InkOf(int layer) noexcept
    {
        switch (layer)
        {
        case 91:
            return kWireInk;
        case 92:
            return kBusInk;
        case 94:
        case 93:
            return kPartInk;
        case 95:
        case 96:
            return kNameInk;
        case 97:
        case 98:
            return kNoteInk;
        default:
            return 0xff505050;
        }
    }

    const Xml* FindSymbol(const Xml& part, std::string_view gate) const
    {
        const auto library = m_libraries.find(NameOf(part["library"], part["library_urn"]));
        if (library == m_libraries.end())
        {
            return nullptr;
        }
        const auto set = library->second.sets.find(part["deviceset"]);
        if (set == library->second.sets.end())
        {
            return nullptr;
        }
        for (const Xml& each : set->second->Find("gates").Items())
        {
            const auto symbol =
                each["name"] == gate ? library->second.symbols.find(each["symbol"]) : library->second.symbols.end();
            if (symbol != library->second.symbols.end())
            {
                return symbol->second;
            }
        }
        return nullptr;
    }

    // The edge of the paper, with the title of the drawing in a corner. It leaves less space for the circuit.
    static bool IsFrame(const Xml& symbol) noexcept
    {
        return std::ranges::any_of(symbol.Items(),
                                   [](const Xml& item) {
                                       const std::string_view text = item.Text();
                                       return item.Name() == "text"sv &&
                                              (text == "&gt;SHEET"sv || text == "&gt;DRAWING_NAME"sv ||
                                               text == "&gt;LAST_DATE_TIME"sv || text == "&gt;AUTHOR"sv);
                                   }) ||
               symbol.Items().empty() ||
               std::ranges::any_of(symbol.Items(), [](const Xml& item) { return item.Name() == "frame"sv; });
    }

    void ReadPart(const Xml& instance)
    {
        const auto part = m_parts.find(instance["part"]);
        const bool isKnown =
            part != m_parts.end() && (*part->second)["library"].find("frames"sv) == std::string_view::npos;
        const Xml* const symbol = isKnown ? FindSymbol(*part->second, instance["gate"]) : nullptr;
        if (!symbol || IsFrame(*symbol))
        {
            return;
        }
        const EagleRotation rotation = RotationOfEagle(instance);
        const PlanTurn turn = PlanTurn::By(rotation.angle, PlaceOfEagle(instance), rotation.isMirrored);
        // Its names can have been moved.
        const bool isMoved = instance["smashed"] == "yes"sv;
        for (const Xml& item : symbol->Items())
        {
            if (item.Name() != "text"sv || !isMoved || !item.Text().starts_with("&gt;"sv))
            {
                ReadThing(item, turn, rotation, part->second);
            }
        }
        for (const Xml& item : instance.Items())
        {
            const std::string_view name = item["name"];
            if (item.Name() == "attribute"sv && isMoved && item["display"] != "off"sv)
            {
                const std::string_view text = name == "NAME"sv    ? (*part->second)["name"]
                                              : name == "VALUE"sv ? ValueOf(*part->second)
                                                                  : item["value"];
                AddLabel(item, text, {}, {}, static_cast<int>(NumberOfEagle(item, "layer")));
            }
        }
    }

    static std::string_view ValueOf(const Xml& part) noexcept
    {
        return part["value"].empty() ? part["deviceset"] : part["value"];
    }

    void ReadThing(const Xml& item, const PlanTurn& turn, const EagleRotation& rotation, const Xml* owner)
    {
        const std::string_view kind = item.Name();
        const int layer = static_cast<int>(NumberOfEagle(item, "layer"));
        const uint32_t ink = InkOf(layer);
        if (kind == "wire"sv)
        {
            m_circuit.AddLine(turn(MakeEagleWire(item)), ink, NumberOfEagle(item, "width"));
        }
        else if (kind == "circle"sv)
        {
            const double width = NumberOfEagle(item, "width");
            const PlanPlaces circle = turn(MakeCircle(PlaceOfEagle(item), NumberOfEagle(item, "radius")));
            if (width == 0)
            {
                m_circuit.AddArea(circle, ink);
            }
            m_circuit.AddLine(circle, ink, width);
        }
        else if (kind == "rectangle"sv)
        {
            m_circuit.AddArea(turn(MakeEagleRectangle(item)), ink);
        }
        else if (kind == "polygon"sv)
        {
            m_circuit.AddArea(turn(ReadEaglePolygon(item)), ink);
        }
        else if (kind == "junction"sv)
        {
            constexpr double kDot = 1.1;
            m_circuit.AddLine({turn(PlaceOfEagle(item))}, kWireInk, kDot);
        }
        else if (kind == "text"sv)
        {
            const std::string_view text = item.Text();
            const bool isName = text == "&gt;NAME"sv || text == "&gt;PART"sv;
            const std::string_view known = !owner                  ? text
                                           : isName                ? (*owner)["name"]
                                           : text == "&gt;VALUE"sv ? ValueOf(*owner)
                                                                   : text;
            AddLabel(item, known, turn, rotation, layer);
        }
        else if (kind == "label"sv && owner)
        {
            AddLabel(item, (*owner)["name"], turn, rotation, layer);
        }
        else if (kind == "pin"sv)
        {
            DrawPin(item, turn);
        }
    }

    void DrawPin(const Xml& pin, const PlanTurn& turn)
    {
        constexpr double kUnit = 2.54;
        const std::string_view name = pin["length"];
        const double length = name == "point"sv    ? 0
                              : name == "short"sv  ? kUnit
                              : name == "middle"sv ? 2 * kUnit
                                                   : 3 * kUnit;
        const EagleRotation own = RotationOfEagle(pin);
        const PlanTurn along = PlanTurn::By(own.angle, PlaceOfEagle(pin), own.isMirrored);
        const PlanPlace end = turn(along(PlanPlace{length, 0}));
        if (length > 0)
        {
            m_circuit.AddLine({turn(along(PlanPlace{0, 0})), end}, kPartInk, 0.15);
        }
        const std::string_view visible = pin["visible"];
        if (visible == "off"sv || visible == "pad"sv)
        {
            return;
        }
        const PlanPlace place = turn(along(PlanPlace{length + 1.2, 0}));
        const bool isUpright = std::abs(place.y - end.y) > std::abs(place.x - end.x);
        const bool isBackwards = isUpright ? place.y > end.y : place.x < end.x;
        const std::string_view text = pin["name"];
        m_circuit.AddLabel({.text = FromXml(text.substr(0, text.find('@'))), // Behind it, there is only a number.
                            .place = place,
                            .height = 1.5,
                            .angle = isUpright ? 90.0 : 0.0,
                            .across = isBackwards ? Side::Right : Side::Left},
                           kNameInk);
    }

    void AddLabel(const Xml& item, std::string_view text, const PlanTurn& turn, const EagleRotation& rotation,
                  int layer)
    {
        if (!text.starts_with("&gt;"sv))
        {
            m_circuit.AddLabel(MakeEagleLabel(item, FromXml(text), turn, rotation), InkOf(layer));
        }
    }

    std::map<std::string, Library> m_libraries;
    std::map<std::string_view, const Xml*> m_parts;
    Circuit m_circuit;
};

} // namespace

std::unique_ptr<PictureReader> DrawEagleCircuit(const Xml& circuit)
{
    const std::vector<Xml>& sheets = circuit.Find("sheets").Items();
    Require(!sheets.empty());
    return CircuitReader(circuit).Read(sheets[0]);
}

} // namespace lc
