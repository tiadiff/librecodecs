#include "pch.h"

#include "common/text.h"
#include "common/unpack.h"
#include "common/xml.h"
#include "diagrams/canvas.h"
#include "diagrams/graphml_file.h"
#include "office/shapes.h"
#include "office/web_page.h"

#include <charconv>
#include <cmath>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;

constexpr float kPixel = 0.75f; // An inch has 96 of them.
constexpr uint32_t kBlack = 0xff000000;

float ToNumber(std::string_view text, float usual = 0) noexcept
{
    float number = usual;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

// "#ff000080" is half of a red.
uint32_t ToColor(std::string_view text) noexcept
{
    constexpr size_t kWithOpacity = 9;
    if (text.size() != kWithOpacity)
    {
        return ColorFromCss(text);
    }
    uint32_t opacity = 0;
    std::from_chars(text.data() + 7, text.data() + kWithOpacity, opacity, 16);
    return (ColorFromCss(text.substr(0, 7)) & 0xffffff) | opacity << 24;
}

struct KnownShape
{
    std::string_view name;
    std::string_view outline;
};
constexpr KnownShape kShapes[] = {
    {"roundrectangle", "roundRect"},
    {"ellipse", "ellipse"},
    {"parallelogram", "parallelogram"},
    {"hexagon", "hexagon"},
    {"triangle", "triangle"},
    {"rectangle3d", "bevel"},
    {"octagon", "octagon"},
    {"diamond", "diamond"},
    {"trapezoid", "trapezoid"},
    {"trapezoid2", "flowChartManualOperation"},
    {"star5", "star5"},
    {"star8", "star8"},
    // The last words of the names that belong to its libraries
    {"decision", "diamond"},
    {"relationship", "diamond"},
    {"attribute", "ellipse"},
    {"start1", "ellipse"},
    {"start2", "ellipse"},
    {"onPageReference", "ellipse"},
    {"terminator", "flowChartTerminator"},
    {"cloud", "cloud"},
    {"data", "parallelogram"},
    {"dataBase", "can"},
    {"document", "flowChartDocument"},
    {"predefinedProcess", "flowChartPredefinedProcess"},
    {"preparation", "hexagon"},
    {"internalStorage", "flowChartInternalStorage"},
    {"manualInput", "flowChartManualInput"},
    {"manualOperation", "flowChartManualOperation"},
    {"directData", "flowChartMagneticDrum"},
    {"storedData", "flowChartMagneticDrum"},
    {"offPageReference", "flowChartOffpageConnector"},
    {"loopLimit", "snip2SameRect"},
    {"card", "snip1Rect"},
    {"paperType", "wave"},
    {"delay", "flowChartDelay"},
    {"SimpleChemical", "ellipse"},
    {"Macromolecule", "roundRect"},
    {"Complex", "octagon"},
    {"Gateway", "diamond"},
    {"Event", "ellipse"},
    {"Activity", "roundRect"},
};

class Graph
{
public:
    explicit Graph(const Xml& root) : m_root(root) {}

    std::unique_ptr<PictureReader> Draw()
    {
        for (const Xml& data : m_root.Items())
        {
            for (const Xml& resource : data.Find("Resources").Items())
            {
                m_resources.insert_or_assign(resource["id"], &resource);
            }
        }
        FindPlaces(m_root.Find("graph"), 0);
        PutInOrder();
        DrawNodes(m_root.Find("graph"), 0);
        DrawEdges(m_root.Find("graph"), 0);
        for (const Xml* const label : m_labels)
        {
            DrawLabelOfEdge(*label);
        }
        return m_canvas.Finish();
    }

private:
    static constexpr int kDeepest = 40;

    struct Node
    {
        Frame frame;
        std::string_view outline;
    };
    struct Place
    {
        const Xml* look = nullptr;
        Frame frame;
    };

    // What it looks like. Groups have two looks, for when they are open and closed.
    static const Xml& LookOf(const Xml& thing) noexcept
    {
        static const Xml nothing;
        for (const Xml& data : thing.Items())
        {
            if (data.Name() != "data"sv || data.Items().empty())
            {
                continue;
            }
            const Xml& look = data.Items()[0];
            const Xml& choice = look.Find("Realizers");
            if (!choice.IsNothing() && !choice.Items().empty())
            {
                const auto active = static_cast<size_t>(std::max(ToNumber(choice["active"]), 0.0f));
                return choice.Items()[std::min(active, choice.Items().size() - 1)];
            }
            if (!look.Find("Geometry").IsNothing() || !look.Find("Path").IsNothing())
            {
                return look;
            }
        }
        return nothing;
    }

    void FindPlaces(const Xml& graph, int depth)
    {
        for (const Xml& item : graph.Items())
        {
            if (item.Name() != "node"sv || depth > kDeepest)
            {
                continue;
            }
            if (const Xml& look = LookOf(item); !look.IsNothing())
            {
                const Xml& place = look.Find("Geometry");
                const float x = ToNumber(place["x"]) * kPixel;
                const float y = ToNumber(place["y"]) * kPixel;
                m_places.push_back(
                    {&look, {x, y, x + ToNumber(place["width"]) * kPixel, y + ToNumber(place["height"]) * kPixel}});
            }
            FindPlaces(item.Find("graph"), depth + 1);
        }
        std::ranges::sort(m_places, {}, &Place::look);
    }

    // Some programs only write what there is, and leave the rest to yEd. Then all of it is in the same place.
    void PutInOrder()
    {
        const auto isAtFirst = [&](const Place& place) {
            return place.frame.left == m_places[0].frame.left && place.frame.top == m_places[0].frame.top;
        };
        if (m_places.size() < 2 || !std::ranges::all_of(m_places, isAtFirst))
        {
            return;
        }
        constexpr float kLetter = 7 * kPixel;
        constexpr float kSpace = 40 * kPixel;
        float width = 0;
        float height = 0;
        for (const auto& [look, frame] : m_places)
        {
            const auto letters = static_cast<float>(look->Find("NodeLabel").Text().size());
            width = std::max({width, frame.Width(), std::min(letters, 30.0f) * kLetter});
            height = std::max(height, frame.Height());
        }
        const auto columns = static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(m_places.size()))));
        for (size_t i = 0; i < m_places.size(); ++i)
        {
            Frame& frame = m_places[i].frame;
            frame = frame.Moved(static_cast<float>(i % columns) * (width + kSpace) - frame.left,
                                static_cast<float>(i / columns) * (height + kSpace) - frame.top);
        }
    }

    void DrawNodes(const Xml& graph, int depth)
    {
        for (const Xml& item : graph.Items())
        {
            if (item.Name() != "node"sv || depth > kDeepest)
            {
                continue;
            }
            const Xml& look = LookOf(item);
            if (!look.IsNothing())
            {
                DrawNode(item["id"], look);
            }
            DrawNodes(item.Find("graph"), depth + 1);
        }
    }

    static std::string_view OutlineOf(const Xml& look) noexcept
    {
        std::string_view name = look.Find("Shape")["type"];
        if (name.empty())
        {
            name = look["configuration"];
            name = name.substr(0, name.find(".withShadow"sv));
            name.remove_prefix(name.rfind('.') + 1);
        }
        const auto* const known = std::ranges::find(kShapes, name, &KnownShape::name);
        return known != std::end(kShapes) ? known->outline : "rect"sv;
    }

    static Pen ReadPen(const Xml& style) noexcept
    {
        const std::string_view kind = style["type"];
        return {.color = style["hasColor"] == "false"sv ? 0 : ToColor(style["color"]),
                .width = std::clamp(ToNumber(style["width"], 1), 0.0f, 100.0f) * kPixel,
                .dashes = kind.starts_with("dotted"sv)   ? Pen::Dashes::Dots
                          : kind.starts_with("dashed"sv) ? Pen::Dashes::Dashes
                                                         : Pen::Dashes::None};
    }

    void DrawNode(std::string_view id, const Xml& look)
    {
        const auto place = std::ranges::lower_bound(m_places, &look, {}, &Place::look);
        const Frame frame = place->frame;
        const std::string_view outline = OutlineOf(look);
        m_nodes.insert_or_assign(id, Node{frame, outline});
        const bool isPicture = look.Name() == "SVGNode"sv || look.Name() == "ImageNode"sv;
        if (isPicture)
        {
            const std::string_view number = look.Name() == "SVGNode"sv
                                                ? look.Find("SVGModel").Find("SVGContent")["refid"]
                                                : look.Find("Image")["refid"];
            if (auto picture = FindPicture(number))
            {
                m_canvas.AddPicture(std::move(picture), frame);
            }
        }
        else
        {
            const Xml& fill = look.Find("Fill");
            const bool isEmpty = fill["transparent"] == "true"sv || fill["hasColor"] == "false"sv;
            Paint paint{.color = isEmpty ? 0 : ToColor(fill["color"])};
            if (const uint32_t other = ToColor(fill["color2"]); other != 0 && paint.color != 0)
            {
                paint.stops = {{0, paint.color}, {1, other}};
                paint.angle = 45;
            }
            m_canvas.AddBox(
                frame,
                {.outline = std::string(outline), .paint = std::move(paint), .pen = ReadPen(look.Find("BorderStyle"))});
        }
        const bool isTable = look["configuration"].ends_with("big_entity"sv);
        const Xml* before = nullptr;
        for (const Xml& label : look.Items())
        {
            if (label.Name() == "NodeLabel"sv)
            {
                DrawLabel(label, {frame.left, frame.top}, frame.Width());
                if (isTable && !before)
                {
                    // The names of the columns are below that of the table.
                    const float line = frame.top + 24 * kPixel;
                    m_canvas.AddConnection({.places = {{frame.left, line}, {frame.right, line}},
                                            .pen = ReadPen(look.Find("BorderStyle"))});
                }
                before = &label;
            }
        }
        const Xml& details = look.Find("UML");
        float top = frame.top + 26 * kPixel;
        for (const std::string_view part : {"AttributeLabel"sv, "MethodLabel"sv})
        {
            const std::wstring text = FromXml(details.Find(part).Text());
            if (!text.empty())
            {
                const Letters letters = {.font = L"Segoe UI", .size = 12 * kPixel, .color = kBlack};
                m_canvas.AddConnection(
                    {.places = {{frame.left, top}, {frame.right, top}}, .pen = ReadPen(look.Find("BorderStyle"))});
                m_canvas.AddText([=](float) { return MakeLines(text, letters, Side::Left); },
                                 {.frame = {frame.left + 4, top + 2, frame.right, top + 12},
                                  .across = Side::Left,
                                  .down = Side::Left,
                                  .isWrapped = false});
                top += (6 + 15 * static_cast<float>(std::ranges::count(text, L'\n') + 1)) * kPixel;
            }
        }
    }

    std::shared_ptr<const Picture> FindPicture(std::string_view number)
    {
        const auto known = m_pictures.find(number);
        if (known != m_pictures.end())
        {
            return known->second;
        }
        const auto resource = m_resources.find(number);
        std::shared_ptr<const Picture> picture;
        if (resource != m_resources.end())
        {
            constexpr int kEnough = 400;
            const std::string_view text = resource->second->Text();
            const bool isDrawing = text.starts_with("&lt;"sv);
            const std::string drawing = isDrawing ? ToUtf8(FromXml(text)) : "";
            picture = LoadPicture(isDrawing ? std::vector<uint8_t>(drawing.begin(), drawing.end()) : FromBase64(text),
                                  kEnough);
        }
        m_pictures.insert_or_assign(number, picture);
        return picture;
    }

    // Its place is measured from the corner of what it belongs to.
    void DrawLabel(const Xml& label, Point origin, float width, bool isOnLine = false)
    {
        const std::wstring text = FromXml(label.Text());
        if (text.empty() || label["visible"] == "false"sv)
        {
            return;
        }
        const std::string_view style = label["fontStyle"];
        const std::string font(label["fontFamily"].empty() || label["fontFamily"] == "Dialog"sv ? "Segoe UI"sv
                                                                                                : label["fontFamily"]);
        const uint32_t color = ToColor(label["textColor"]);
        const Letters letters = {.font = ToWide(font.c_str()),
                                 .size = std::clamp(ToNumber(label["fontSize"], 12), 1.0f, 1000.0f) * kPixel,
                                 .color = color != 0 ? color : kBlack,
                                 .isBold = style.starts_with("bold"sv),
                                 .isItalic = style.ends_with("italic"sv)};
        const std::string_view align = label["alignment"];
        const Side side = align == "left"sv ? Side::Left : align == "right"sv ? Side::Right : Side::Middle;
        const float x = origin.x + ToNumber(label["x"]) * kPixel;
        const float y = origin.y + ToNumber(label["y"]) * kPixel;
        const Frame frame = {x, y, x + ToNumber(label["width"], isOnLine ? 0 : width / kPixel) * kPixel,
                             y + ToNumber(label["height"], 18) * kPixel};
        m_canvas.AddText([=](float) { return MakeLines(text, letters, side); },
                         {.frame = frame,
                          .across = side,
                          .paper = isOnLine ? 0xffffffff : ToColor(label["backgroundColor"]),
                          .angle = ToNumber(label["rotationAngle"]),
                          .isWrapped = false});
    }

    void DrawEdges(const Xml& graph, int depth)
    {
        for (const Xml& item : graph.Items())
        {
            if (item.Name() == "edge"sv)
            {
                DrawEdge(item);
            }
            else if (item.Name() == "node"sv && depth < kDeepest)
            {
                DrawEdges(item.Find("graph"), depth + 1);
            }
        }
    }

    static Tip ToTip(std::string_view name) noexcept
    {
        constexpr std::pair<std::string_view, Tip> kTips[] = {
            {"none", Tip::None},
            {"plain", Tip::TwoLines},
            {"white_delta", Tip::HollowArrow},
            {"diamond", Tip::Diamond},
            {"white_diamond", Tip::HollowDiamond},
            {"circle", Tip::Circle},
            {"transparent_circle", Tip::HollowCircle},
            {"t_shape", Tip::Bar},
            {"dash", Tip::Bar},
            {"skewed_dash", Tip::Bar},
            {"crows_foot_one", Tip::Bar},
            {"crows_foot_one_mandatory", Tip::Bar},
            {"crows_foot_one_optional", Tip::Bar},
            {"crows_foot_many", Tip::Fork},
            {"crows_foot_many_mandatory", Tip::Fork},
            {"crows_foot_many_optional", Tip::Fork},
        };
        const auto* const found = std::ranges::find(kTips, name, &std::pair<std::string_view, Tip>::first);
        return name.empty() ? Tip::None : found != std::end(kTips) ? found->second : Tip::Arrow;
    }

    void DrawEdge(const Xml& edge)
    {
        const Xml& look = LookOf(edge);
        const auto source = m_nodes.find(edge["source"]);
        const auto target = m_nodes.find(edge["target"]);
        if (look.IsNothing() || source == m_nodes.end() || target == m_nodes.end())
        {
            return;
        }
        const Xml& path = look.Find("Path");
        const auto portOf = [&](const Node& node, std::string_view x, std::string_view y) {
            return Point{(node.frame.left + node.frame.right) / 2 + ToNumber(path[x]) * kPixel,
                         (node.frame.top + node.frame.bottom) / 2 + ToNumber(path[y]) * kPixel};
        };
        std::vector<Point> places = {portOf(source->second, "sx", "sy")};
        for (const Xml& point : path.Items())
        {
            if (point.Name() == "Point"sv)
            {
                places.push_back({ToNumber(point["x"]) * kPixel, ToNumber(point["y"]) * kPixel});
            }
        }
        places.push_back(portOf(target->second, "tx", "ty"));
        const Xml& style = look.Find("LineStyle");
        const Xml& tips = look.Find("Arrows");
        const bool isCurved =
            look.Name() == "SplineEdge"sv || look.Name() == "QuadCurveEdge"sv || look.Name() == "BezierEdge"sv;
        places.front() = Leave(source->second, places[0], places[1]);
        places.back() = Leave(target->second, places.back(), places[places.size() - 2]);
        const float left = places[0].x;
        const float top = places[0].y;
        m_canvas.AddConnection({.places = std::move(places),
                                .pen = ReadPen(style),
                                .corners = isCurved ? Connection::Corners::Curved
                                           : look.Find("BendStyle")["smoothed"] == "true"sv
                                               ? Connection::Corners::Round
                                               : Connection::Corners::Sharp,
                                .first = ToTip(tips["source"]),
                                .last = ToTip(tips["target"])});
        for (const Xml& label : look.Items())
        {
            if (label.Name() == "EdgeLabel"sv)
            {
                m_labels.push_back(&label);
                m_origins.push_back({left, top});
            }
        }
    }

    // They are above all lines.
    void DrawLabelOfEdge(const Xml& label)
    {
        DrawLabel(label, m_origins[static_cast<size_t>(std::ranges::find(m_labels, &label) - m_labels.begin())], 0,
                  true);
    }

    // The line begins in the box, but it is only seen outside of it.
    static Point Leave(const Node& node, Point inside, Point outside) noexcept
    {
        const auto isInside = [&](Point place) {
            const Point middle = {(node.frame.left + node.frame.right) / 2, (node.frame.top + node.frame.bottom) / 2};
            const Point edge = LeaveBox(node.frame, node.outline, place);
            return std::hypot(place.x - middle.x, place.y - middle.y) <=
                   std::hypot(edge.x - middle.x, edge.y - middle.y);
        };
        if (isInside(outside) || !isInside(inside))
        {
            return inside;
        }
        constexpr int kSteps = 16;
        for (int i = 0; i < kSteps; ++i)
        {
            const Point middle = {(inside.x + outside.x) / 2, (inside.y + outside.y) / 2};
            (isInside(middle) ? inside : outside) = middle;
        }
        return outside;
    }

    const Xml& m_root;
    std::map<std::string_view, const Xml*> m_resources;
    std::map<std::string_view, std::shared_ptr<const Picture>> m_pictures;
    std::vector<Place> m_places; // of all nodes. Their looks are in the order in which they are in memory.
    std::map<std::string_view, Node> m_nodes;
    std::vector<const Xml*> m_labels;
    std::vector<Point> m_origins;
    Canvas m_canvas;
};

} // namespace

bool IsGraphMl(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return NameOfRoot(text) == "graphml"sv && text.find("yworks.com/xml/graphml"sv) != text.npos;
}

std::unique_ptr<PictureReader> OpenGraphMl(const std::vector<uint8_t>& file)
{
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()});
    return Graph(root).Draw();
}

} // namespace lc
