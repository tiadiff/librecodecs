#include "pch.h"

#include "electronics/eagle_file.h"
#include "common/xml.h"
#include "electronics/board.h"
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
using Layer = Board::Layer;

// A board as it is seen from above. What is on its other side is not there.
class BoardReader
{
public:
    explicit BoardReader(const Xml& board) : m_root(board)
    {
        for (const Xml& library : board.Find("libraries").Items())
        {
            for (const Xml& part : library.Find("packages").Items())
            {
                // The same library can be there in several versions.
                const std::string name = std::string(library["name"]) + '\n' + std::string(library["urn"]) + '\n';
                m_parts[name + std::string(part["name"])] = &part;
            }
        }
    }

    std::unique_ptr<PictureReader> Read()
    {
        for (const Xml& item : m_root.Find("plain").Items())
        {
            ReadThing(item, {}, {}, {});
        }
        for (const Xml& signal : m_root.Find("signals").Items())
        {
            std::ranges::for_each(signal.Items(), [&](const Xml& item) { ReadThing(item, {}, {}, {}); });
        }
        for (const Xml& element : m_root.Find("elements").Items())
        {
            ReadPart(element);
        }
        return m_board.Finish();
    }

private:
    // What is said by the numbers of the layers. Everything else is for those who make the board.
    static constexpr int kTop = 1;
    static constexpr int kBottom = 16;
    static constexpr int kEdge = 20;
    static constexpr int kPrint = 21;
    static constexpr int kOtherPrint = 22;
    static constexpr int kNames = 25;
    static constexpr int kOtherNames = 26;
    static constexpr int kCutOut = 46;

    int LayerOf(const Xml& item, bool isMirrored) const noexcept
    {
        const int layer = static_cast<int>(NumberOfEagle(item, "layer"));
        if (!isMirrored)
        {
            return layer;
        }
        constexpr std::array<std::pair<int, int>, 3> kSides = {
            {{kTop, kBottom}, {kPrint, kOtherPrint}, {kNames, kOtherNames}}};
        for (const auto& [one, other] : kSides)
        {
            if (layer == one || layer == other)
            {
                return layer == one ? other : one;
            }
        }
        return layer;
    }

    void ReadPart(const Xml& element)
    {
        const std::string library = std::string(element["library"]) + '\n' + std::string(element["library_urn"]) + '\n';
        const auto found = m_parts.find(library + std::string(element["package"]));
        if (found == m_parts.end())
        {
            return;
        }
        const EagleRotation rotation = RotationOfEagle(element);
        const PlanTurn turn = PlanTurn::By(rotation.angle, PlaceOfEagle(element), rotation.isMirrored);
        // Its name can have been moved.
        bool hasName = false;
        for (const Xml& item : element.Items())
        {
            if (item.Name() == "attribute"sv && item["name"] == "NAME"sv)
            {
                hasName = true;
                if (LayerOf(item, false) == kNames && item["display"] != "off"sv)
                {
                    AddLabel(item, element["name"], {}, {});
                }
            }
        }
        for (const Xml& item : found->second->Items())
        {
            if (item.Name() != "text"sv || !hasName || item.Text() != "&gt;NAME"sv)
            {
                ReadThing(item, turn, rotation, element["name"]);
            }
        }
    }

    void ReadThing(const Xml& item, const PlanTurn& turn, const EagleRotation& rotation, std::string_view name)
    {
        const std::string_view kind = item.Name();
        const int layer = LayerOf(item, rotation.isMirrored);
        const std::optional<Layer> target = layer == kTop                        ? std::optional(Layer::Copper)
                                            : layer == kPrint || layer == kNames ? std::optional(Layer::Print)
                                                                                 : std::nullopt;
        if (kind == "wire"sv)
        {
            AddLine(MakeEagleWire(item), turn, layer, target, NumberOfEagle(item, "width"));
        }
        else if (kind == "circle"sv)
        {
            const double width = NumberOfEagle(item, "width");
            const double radius = NumberOfEagle(item, "radius");
            const PlanPlaces circle = MakeCircle(PlaceOfEagle(item), radius);
            AddLine(circle, turn, layer, target, width);
            if (width == 0 && target)
            {
                m_board.AddArea(*target, turn(circle)); // That means that it is filled.
            }
        }
        else if (kind == "rectangle"sv && target)
        {
            m_board.AddArea(*target, turn(MakeEagleRectangle(item)));
        }
        else if (kind == "polygon"sv && target && item["pour"] != "cutout"sv)
        {
            m_board.AddArea(*target, turn(ReadEaglePolygon(item)));
        }
        else if (kind == "text"sv && target == Layer::Print)
        {
            AddLabel(item, name, turn, rotation);
        }
        else if (kind == "hole"sv)
        {
            const double drill = NumberOfEagle(item, "drill");
            m_board.AddHole(turn(PlaceOfEagle(item)), drill, drill);
        }
        else if (kind == "via"sv)
        {
            const double drill = NumberOfEagle(item, "drill");
            const double width = NumberOfEagle(item, "diameter", drill + 0.4);
            m_board.AddLine(Layer::Copper, {turn(PlaceOfEagle(item))}, std::max(width, drill + 0.3));
            m_board.AddHole(turn(PlaceOfEagle(item)), drill, drill);
        }
        else if (kind == "smd"sv && layer == kTop)
        {
            AddPad(item, turn, NumberOfEagle(item, "dx"), NumberOfEagle(item, "dy"),
                   NumberOfEagle(item, "roundness") / 200);
        }
        else if (kind == "pad"sv)
        {
            // Without a width, the rules of the board say how much is around the hole. Usually, that is a quarter of
            // it.
            const double drill = NumberOfEagle(item, "drill");
            const double usual = drill + 2 * std::clamp(drill / 4, 0.25, 0.51);
            const double width = std::max(NumberOfEagle(item, "diameter"), usual);
            const std::string_view shape = item["shape"];
            AddPad(item, turn, shape == "long"sv ? 2 * width : width, width, shape == "square"sv ? 0 : 0.5);
            m_board.AddHole(turn(PlaceOfEagle(item)), drill, drill);
        }
    }

    void AddLine(PlanPlaces places, const PlanTurn& turn, int layer, const std::optional<Layer>& target, double width)
    {
        places = turn(std::move(places));
        if (layer == kEdge || layer == kCutOut)
        {
            m_board.AddEdge(std::move(places));
        }
        else if (target)
        {
            constexpr double kThinnest = 0.1;
            m_board.AddLine(*target, places, std::max(width, kThinnest));
        }
    }

    // The roundness goes from 0 for a rectangle to 0.5 for one without any corner.
    void AddPad(const Xml& item, const PlanTurn& turn, double width, double height, double roundness)
    {
        const double round = std::clamp(roundness, 0.0, 0.5) * std::min(width, height);
        const PlanTurn own = PlanTurn::By(RotationOfEagle(item).angle, PlaceOfEagle(item));
        const double x = width / 2 - round;
        const double y = height / 2 - round;
        const PlanPlaces corners =
            turn(PlanPlaces{own({-x, -y}), own({x, -y}), own({x, y}), own({-x, y}), own({-x, -y})});
        m_board.AddArea(Layer::Pad, corners);
        if (round > 0)
        {
            m_board.AddLine(Layer::Pad, corners, 2 * round);
        }
    }

    void AddLabel(const Xml& item, std::string_view name, const PlanTurn& turn, const EagleRotation& rotation)
    {
        std::string_view text = item.Name() == "text"sv ? item.Text() : name;
        text = text == "&gt;NAME"sv ? name : text;
        if (!text.starts_with("&gt;"sv) && RotationOfEagle(item).isMirrored == rotation.isMirrored)
        {
            m_board.AddLabel(MakeEagleLabel(item, FromXml(text), turn, rotation));
        }
    }

    const Xml& m_root;
    std::map<std::string, const Xml*> m_parts;
    Board m_board;
};

} // namespace

bool IsEagleFile(std::span<const uint8_t> beginning) noexcept
{
    return NameOfRoot({reinterpret_cast<const char*>(beginning.data()), beginning.size()}) == "eagle"sv;
}

std::unique_ptr<PictureReader> OpenEagleFile(const std::vector<uint8_t>& file)
{
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()});
    const Xml& drawing = root.Find("drawing");
    const Xml& circuit = drawing.Find("schematic");
    if (!circuit.IsNothing())
    {
        return DrawEagleCircuit(circuit);
    }
    const Xml& board = drawing.Find("board");
    Require(!board.IsNothing());
    return BoardReader(board).Read();
}

} // namespace lc
