#include "pch.h"

#include "common/encoded_text.h"
#include "common/text.h"
#include "common/unpack.h"
#include "common/xml.h"
#include "diagrams/canvas.h"
#include "diagrams/graph_model.h"
#include "office/outlines.h"
#include "office/shapes.h"
#include "office/web_page.h"

#include <charconv>
#include <cmath>
#include <format>
#include <map>

#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;

constexpr float kPixel = 0.75f; // All lengths in the files are pixels, of which an inch has 96.

float ToNumber(std::string_view text, float usual = 0) noexcept
{
    float number = usual;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
    return error == std::errc() && std::isfinite(number) ? number : usual;
}

// 0 if there is none. Newer ones can be two, of which the second one is for dark screens.
uint32_t ReadColor(std::string_view value, uint32_t usual = 0) noexcept
{
    if (value.starts_with("light-dark("sv))
    {
        value.remove_prefix(11);
        value = value.substr(0, value.starts_with("rgb"sv) ? value.find(')') : value.find_first_of(",)"));
    }
    const bool isUsual = value.empty() || value == "default"sv || value == "inherit"sv;
    return isUsual ? usual : value == "none"sv ? 0 : ColorFromCss(value);
}

// "rounded=1;fillColor=#ffffff;". The first word can be the name of a style that everybody knows.
class Style
{
public:
    Style() = default;
    explicit Style(std::string_view text)
    {
        while (!text.empty())
        {
            const std::string_view part = text.substr(0, text.find(';'));
            text.remove_prefix(std::min(part.size() + 1, text.size()));
            const size_t sign = part.find('=');
            if (sign != part.npos)
            {
                m_values.insert_or_assign(part.substr(0, sign), part.substr(sign + 1));
            }
            else if (m_name.empty())
            {
                m_name = part;
            }
        }
    }

    std::string_view Name() const noexcept { return m_name; }
    std::string_view operator[](std::string_view name) const
    {
        const auto found = m_values.find(name);
        return found != m_values.end() ? found->second : std::string_view();
    }
    float Number(std::string_view name, float usual = 0) const { return ToNumber((*this)[name], usual); }
    bool Is(std::string_view name, bool usual = false) const
    {
        const std::string_view value = (*this)[name];
        return value.empty() ? usual : value != "0"sv;
    }
    uint32_t Color(std::string_view name, uint32_t usual = 0) const { return ReadColor((*this)[name], usual); }

private:
    std::string_view m_name;
    std::map<std::string_view, std::string_view> m_values;
};

struct Cell
{
    const Xml* element = nullptr;
    const Xml* geometry = nullptr;
    const Xml* details = nullptr; // what somebody has written about it
    std::string_view label;
    Style style;
    std::string_view kind; // the shape
    bool isBox = false;
    bool isLine = false;
    bool isSeen = false;
    Cell* parent = nullptr;
    std::vector<Cell*> children;
    Frame frame;              // on the paper
    std::vector<Point> route; // of a line
};

// How shapes are called here, and by Office
struct KnownShape
{
    std::string_view name;
    std::string_view outline;
};
constexpr KnownShape kShapes[] = {
    {"ellipse", "ellipse"},
    {"doubleEllipse", "ellipse"},
    {"startState", "ellipse"},
    {"endState", "ellipse"},
    {"orEllipse", "flowChartOr"},
    {"sumEllipse", "flowChartSummingJunction"},
    {"waypoint", "ellipse"},
    {"rhombus", "diamond"},
    {"associativeEntity", "diamond"},
    {"triangle", "triangle"},
    {"hexagon", "hexagon"},
    {"parallelogram", "parallelogram"},
    {"trapezoid", "trapezoid"},
    {"cylinder", "can"},
    {"cylinder2", "can"},
    {"cylinder3", "can"},
    {"cylinder3d", "can"},
    {"datastore", "can"},
    {"cloud", "cloud"},
    {"process", "flowChartPredefinedProcess"},
    {"process2", "flowChartPredefinedProcess"},
    {"document", "flowChartDocument"},
    {"note", "foldedCorner"},
    {"note2", "foldedCorner"},
    {"card", "snip1Rect"},
    {"loopLimit", "snip2SameRect"},
    {"cube", "cube"},
    {"isoCube", "cube"},
    {"step", "chevron"},
    {"tape", "wave"},
    {"manualInput", "flowChartManualInput"},
    {"internalStorage", "flowChartInternalStorage"},
    {"offPageConnector", "flowChartOffpageConnector"},
    {"delay", "flowChartDelay"},
    {"display", "flowChartPreparation"},
    {"dataStorage", "flowChartMagneticDrum"},
    {"cross", "plus"},
    {"corner", "corner"},
    {"callout", "wedgeRectCallout"},
    {"singleArrow", "rightArrow"},
    {"doubleArrow", "leftRightArrow"},
    {"curlyBracket", "leftBrace"},
    {"actor", "flowChartDelay"},
    {"decision", "diamond"},
    {"terminator", "flowChartTerminator"},
    {"start_1", "ellipse"},
    {"start_2", "ellipse"},
    {"on-page_reference", "ellipse"},
    {"document2", "flowChartDocument"},
    {"multi-document", "flowChartMultidocument"},
    {"data", "parallelogram"},
    {"database", "can"},
    {"direct_data", "flowChartMagneticDrum"},
    {"stored_data", "flowChartMagneticDrum"},
    {"manual_input", "flowChartManualInput"},
    {"manual_operation", "flowChartManualOperation"},
    {"preparation", "hexagon"},
    {"predefined_process", "flowChartPredefinedProcess"},
    {"internal_storage", "flowChartInternalStorage"},
    {"or", "flowChartOr"},
    {"summing_function", "flowChartSummingJunction"},
    {"sort", "flowChartSort"},
    {"collate", "flowChartCollate"},
    {"merge_or_storage", "flowChartMerge"},
    {"off-page_reference", "flowChartOffpageConnector"},
    {"gateway", "diamond"},
    {"gateway2", "diamond"},
    {"event", "ellipse"},
    {"task", "roundRect"},
    {"star", "star5"},
    {"heart", "heart"},
    {"sun", "sun"},
    {"moon", "moon"},
    {"pentagon", "pentagon"},
    {"octagon2", "octagon"},
    {"cloud_callout", "cloudCallout"},
    {"rectangular_callout", "wedgeRectCallout"},
    {"oval_callout", "wedgeEllipseCallout"},
    {"no_symbol", "noSmoking"},
    {"smiley", "smileyFace"},
    {"flash", "lightningBolt"},
    {"donut", "donut"},
};

// Draws one of the shapes that somebody has made for this diagram. The whole description is in the style.
class Stencil
{
public:
    // Nothing if it is damaged
    static std::string Unpack(std::string_view packed)
    {
        constexpr size_t kLongest = 10 << 20;
        const std::vector<uint8_t> text = UnpackBare(FromBase64(packed), kLongest);
        const std::string whole(text.begin(), text.end());
        return whole.starts_with('%') ? FromPercent(whole) : whole;
    }

    Stencil(Canvas& canvas, const Frame& frame, uint32_t paper, const Pen& pen, const D2D1::Matrix3x2F& turn)
        : m_canvas(canvas), m_frame(frame), m_turn(turn), m_look{paper, pen}
    {
    }

    void Draw(const Xml& shape)
    {
        const float width = ToNumber(shape["w"], 100);
        const float height = ToNumber(shape["h"], 100);
        if (!(width > 0 && height > 0))
        {
            return;
        }
        m_scale = {m_frame.Width() / width, m_frame.Height() / height};
        if (shape["aspect"] == "fixed"sv)
        {
            const float smaller = std::min(m_scale.x, m_scale.y);
            m_scale = {smaller, smaller};
        }
        for (const std::string_view part : {"background"sv, "foreground"sv})
        {
            std::ranges::for_each(shape.Find(part).Items(), [&](const Xml& step) { Do(step); });
        }
    }

private:
    struct Look
    {
        uint32_t paper = 0;
        Pen pen;
    };

    Point At(const Xml& step, std::string_view x = "x"sv, std::string_view y = "y"sv) const noexcept
    {
        return {m_frame.left + ToNumber(step[x]) * m_scale.x, m_frame.top + ToNumber(step[y]) * m_scale.y};
    }

    Frame FrameOf(const Xml& step) const noexcept
    {
        const Point begin = At(step);
        return {begin.x, begin.y, begin.x + ToNumber(step["w"]) * m_scale.x, begin.y + ToNumber(step["h"]) * m_scale.y};
    }

    void Do(const Xml& step)
    {
        const std::string_view name = step.Name();
        if (name == "path"sv)
        {
            m_outline = {};
            std::ranges::for_each(step.Items(), [&](const Xml& each) { AddToPath(each); });
        }
        else if (name == "rect"sv)
        {
            m_outline = Outline::Around(FrameOf(step));
        }
        else if (name == "ellipse"sv || name == "roundrect"sv)
        {
            const float round = std::min(ToNumber(step["arcsize"], 15) / 100, 0.5f);
            const std::string_view outline = name == "ellipse"sv ? "ellipse"sv : "roundRect"sv;
            m_outline = MakeNamedOutline(outline, FrameOf(step), {{"adj", round}}).outline;
        }
        else if (name == "fill"sv || name == "stroke"sv || name == "fillstroke"sv)
        {
            m_canvas.AddOutline(m_outline, {.color = name == "stroke"sv ? 0 : m_look.paper},
                                name == "fill"sv ? Pen() : m_look.pen, m_turn);
        }
        else if (name == "fillcolor"sv)
        {
            m_look.paper = ColorFromCss(step["color"]);
        }
        else if (name == "strokecolor"sv)
        {
            m_look.pen.color = ColorFromCss(step["color"]);
        }
        else if (name == "strokewidth"sv)
        {
            m_look.pen.width = ToNumber(step["width"], 1) * (step["fixed"] == "1"sv ? kPixel : m_scale.x);
        }
        else if (name == "save"sv)
        {
            m_saved.push_back(m_look);
        }
        else if (name == "restore"sv && !m_saved.empty())
        {
            m_look = m_saved.back();
            m_saved.pop_back();
        }
    }

    void AddToPath(const Xml& step)
    {
        const std::string_view name = step.Name();
        const Point end = At(step);
        if (name == "move"sv)
        {
            m_outline.MoveTo(end.x, end.y);
        }
        else if (name == "line"sv)
        {
            m_outline.LineTo(end.x, end.y);
        }
        else if (name == "quad"sv)
        {
            m_outline.CurveTo(At(step, "x1", "y1"), At(step, "x2", "y2"));
        }
        else if (name == "curve"sv)
        {
            m_outline.CurveTo(At(step, "x1", "y1"), At(step, "x2", "y2"), At(step, "x3", "y3"));
        }
        else if (name == "arc"sv && !m_outline.places.empty())
        {
            AddArcTo(m_outline, m_outline.places.back(), ToNumber(step["rx"]) * m_scale.x,
                     ToNumber(step["ry"]) * m_scale.y, ToNumber(step["x-axis-rotation"]) * 0.0174533f,
                     step["large-arc-flag"] == "1"sv, step["sweep-flag"] == "1"sv, end);
        }
        else if (name == "close"sv)
        {
            m_outline.Close();
        }
    }

    Canvas& m_canvas;
    Frame m_frame;
    D2D1::Matrix3x2F m_turn;
    Point m_scale{1, 1};
    Look m_look;
    std::vector<Look> m_saved;
    Outline m_outline;
};

// --- Lines ----------------------------------------------------------------------------------------------------------

// One end of a line
struct End
{
    Point place{};
    Point way{}; // to the outside of the box, along one of the axes. Nothing if nobody knows.
};

// Goes from one end to the other only along the axes. It has to go through all other places.
std::vector<Point> GoAround(const End& from, const End& to, const std::vector<Point>& through)
{
    constexpr float kAway = 15; // from the box before it turns
    std::vector<Point> route = {from.place};
    bool isAcross = from.way.x != 0;
    const auto turnTo = [&](Point next) {
        const Point last = route.back();
        if (last.x != next.x && last.y != next.y)
        {
            route.push_back(isAcross ? Point{next.x, last.y} : Point{last.x, next.y});
            isAcross = !isAcross;
        }
        route.push_back(next);
    };
    if (!through.empty())
    {
        std::ranges::for_each(through, turnTo);
        // The last part has to arrive in the right direction.
        const Point last = route.back();
        const bool arrivesAcross = to.way.x != 0;
        if (last.x != to.place.x && last.y != to.place.y)
        {
            route.push_back(arrivesAcross ? Point{last.x, to.place.y} : Point{to.place.x, last.y});
        }
        route.push_back(to.place);
        return route;
    }
    const Point way = {to.place.x - from.place.x, to.place.y - from.place.y};
    const bool leavesForward = way.x * from.way.x + way.y * from.way.y > 0;
    const bool arrivesForward = way.x * to.way.x + way.y * to.way.y < 0;
    const bool arrivesAcross = to.way.x != 0;
    const Point first = {from.place.x + from.way.x * kAway, from.place.y + from.way.y * kAway};
    const Point last = {to.place.x + to.way.x * kAway, to.place.y + to.way.y * kAway};
    if (isAcross != arrivesAcross)
    {
        if (leavesForward && arrivesForward)
        {
            route.push_back(isAcross ? Point{to.place.x, from.place.y} : Point{from.place.x, to.place.y});
        }
        else
        {
            route.push_back(first);
            route.push_back(isAcross ? Point{first.x, last.y} : Point{last.x, first.y});
            route.push_back(last);
        }
    }
    else if (leavesForward && arrivesForward)
    {
        const Point middle = {(from.place.x + to.place.x) / 2, (from.place.y + to.place.y) / 2};
        route.push_back(isAcross ? Point{middle.x, from.place.y} : Point{from.place.x, middle.y});
        route.push_back(isAcross ? Point{middle.x, to.place.y} : Point{to.place.x, middle.y});
    }
    else
    {
        // Both on the same side, or away from each other
        const bool isSameSide = from.way.x == to.way.x && from.way.y == to.way.y;
        const auto farther = [](float one, float other, float side) {
            return side > 0 ? std::max(one, other) : std::min(one, other);
        };
        if (isSameSide)
        {
            const float x = farther(first.x, last.x, from.way.x);
            const float y = farther(first.y, last.y, from.way.y);
            route.push_back(isAcross ? Point{x, from.place.y} : Point{from.place.x, y});
            route.push_back(isAcross ? Point{x, to.place.y} : Point{to.place.x, y});
        }
        else
        {
            const Point middle = {(first.x + last.x) / 2, (first.y + last.y) / 2};
            route.push_back(first);
            route.push_back(isAcross ? Point{first.x, middle.y} : Point{middle.x, first.y});
            route.push_back(isAcross ? Point{last.x, middle.y} : Point{middle.x, last.y});
            route.push_back(last);
        }
    }
    route.push_back(to.place);
    return route;
}

// A place on a line, by its share of the length
Point AlongRoute(const std::vector<Point>& route, float share) noexcept
{
    float length = 0;
    for (size_t i = 1; i < route.size(); ++i)
    {
        length += std::hypot(route[i].x - route[i - 1].x, route[i].y - route[i - 1].y);
    }
    float left = length * std::clamp(share, 0.0f, 1.0f);
    for (size_t i = 1; i < route.size(); ++i)
    {
        const float each = std::hypot(route[i].x - route[i - 1].x, route[i].y - route[i - 1].y);
        if (left <= each && each > 0)
        {
            return {route[i - 1].x + (route[i].x - route[i - 1].x) * left / each,
                    route[i - 1].y + (route[i].y - route[i - 1].y) * left / each};
        }
        left -= each;
    }
    return route.back();
}

Tip ToTip(std::string_view name, bool isFilled) noexcept
{
    constexpr std::pair<std::string_view, Tip> kTips[] = {
        {"none", Tip::None},           {"open", Tip::TwoLines},    {"openThin", Tip::TwoLines},
        {"oval", Tip::Circle},         {"circle", Tip::Circle},    {"diamond", Tip::Diamond},
        {"diamondThin", Tip::Diamond}, {"ERone", Tip::Bar},        {"ERmandOne", Tip::Bar},
        {"ERmany", Tip::Fork},         {"ERoneToMany", Tip::Fork}, {"ERzeroToMany", Tip::Fork},
        {"ERzeroToOne", Tip::Bar},     {"dash", Tip::Bar},         {"cross", Tip::Bar},
    };
    const auto* const found = std::ranges::find(kTips, name, &std::pair<std::string_view, Tip>::first);
    const Tip tip = found != std::end(kTips) ? found->second : Tip::Arrow;
    return isFilled              ? tip
           : tip == Tip::Arrow   ? Tip::HollowArrow
           : tip == Tip::Circle  ? Tip::HollowCircle
           : tip == Tip::Diamond ? Tip::HollowDiamond
                                 : tip;
}

// --- Diagrams -------------------------------------------------------------------------------------------------------

class GraphModel
{
public:
    explicit GraphModel(const Xml& model) : m_model(model) { ReadCells(); }

    // Null if it is empty
    std::unique_ptr<PictureReader> Draw()
    {
        for (Cell& cell : m_cells)
        {
            if (!cell.parent)
            {
                FindPlaces(cell, {0, 0}, 0);
            }
        }
        for (Cell& cell : m_cells)
        {
            if (!cell.parent)
            {
                DrawCell(cell, 0);
            }
        }
        const uint32_t paper = ReadColor(m_model["background"]);
        return m_canvas.IsEmpty() ? nullptr : m_canvas.Finish(paper != 0 ? paper : kWhite);
    }

private:
    static constexpr int kDeepest = 50;
    static constexpr uint32_t kBlack = 0xff000000;
    static constexpr uint32_t kWhite = 0xffffffff;

    void ReadCells()
    {
        // The label can be in an element around the cell, together with what somebody has written about it.
        std::map<std::string_view, Cell*> known;
        const std::vector<Xml>& items = m_model.Find("root").Items();
        m_cells.reserve(items.size());
        for (const Xml& item : items)
        {
            const bool isWrapped = item.Name() != "mxCell"sv;
            const Xml& element = isWrapped ? item.Find("mxCell") : item;
            if (element.IsNothing())
            {
                continue;
            }
            Cell& cell = m_cells.emplace_back();
            cell.element = &element;
            cell.geometry = &element.Find("mxGeometry");
            cell.label = isWrapped ? item["label"] : element["value"];
            cell.details = isWrapped ? &item : nullptr;
            cell.style = Style(element["style"]);
            cell.isBox = element["vertex"] == "1"sv;
            cell.isLine = element["edge"] == "1"sv;
            const std::string_view shape = cell.style["shape"];
            cell.kind = shape.empty() ? cell.style.Name() : shape;
            known.insert_or_assign(item["id"], &cell);
        }
        for (Cell& cell : m_cells)
        {
            const auto parent = known.find((*cell.element)["parent"]);
            if (parent != known.end() && parent->second != &cell)
            {
                cell.parent = parent->second;
                parent->second->children.push_back(&cell);
            }
        }
        m_known = std::move(known);
    }

    // How far something was moved from its place
    static Point OffsetOf(const Xml& geometry) noexcept
    {
        const auto isOffset = [](const Xml& item) { return item["as"] == "offset"sv; };
        const auto found = std::ranges::find_if(geometry.Items(), isOffset);
        return found != geometry.Items().end()
                   ? Point{ToNumber((*found)["x"]) * kPixel, ToNumber((*found)["y"]) * kPixel}
                   : Point();
    }

    static bool IsHidden(const Cell& cell) { return (*cell.element)["visible"] == "0"sv; }
    static bool HidesChildren(const Cell& cell) { return (*cell.element)["collapsed"] == "1"sv; }

    void FindPlaces(Cell& cell, Point origin, int depth)
    {
        if (depth > kDeepest || IsHidden(cell))
        {
            return;
        }
        cell.isSeen = true;
        const Xml& geometry = *cell.geometry;
        if (cell.isBox)
        {
            const auto number = [&](std::string_view name) { return ToNumber(geometry[name]) * kPixel; };
            const float width = number("width");
            const float height = number("height");
            float x = origin.x + number("x");
            float y = origin.y + number("y");
            if (geometry["relative"] == "1"sv && cell.parent && cell.parent->isBox)
            {
                const Point offset = OffsetOf(geometry);
                const Frame& around = cell.parent->frame;
                x = around.left + ToNumber(geometry["x"]) * around.Width() + offset.x;
                y = around.top + ToNumber(geometry["y"]) * around.Height() + offset.y;
            }
            cell.frame = {x, y, x + width, y + height};
            origin = {x, y};
        }
        for (Cell* const child : HidesChildren(cell) ? std::vector<Cell*>() : cell.children)
        {
            FindPlaces(*child, origin, depth + 1);
        }
    }

    void DrawCell(Cell& cell, int depth)
    {
        if (depth > kDeepest || IsHidden(cell))
        {
            return;
        }
        if (cell.isBox && !(cell.parent && cell.parent->isLine))
        {
            DrawBox(cell);
            DrawLabel(cell);
        }
        else if (cell.isBox)
        {
            DrawLabelOfLine(cell, *cell.parent);
        }
        else if (cell.isLine)
        {
            DrawLine(cell);
        }
        for (Cell* const child : HidesChildren(cell) ? std::vector<Cell*>() : cell.children)
        {
            DrawCell(*child, depth + 1);
        }
        if (cell.isBox && cell.kind == "table"sv)
        {
            DrawLinesOfTable(cell);
        }
    }

    // --- Boxes ------------------------------------------------------------------------------------------------------

    static uint32_t WithOpacity(uint32_t color, float percent) noexcept
    {
        const float opacity = static_cast<float>(color >> 24) * std::clamp(percent, 0.0f, 100.0f) / 100;
        return (color & 0xffffff) | static_cast<uint32_t>(opacity + 0.5f) << 24;
    }

    static bool IsPlain(std::string_view kind) noexcept
    {
        return kind == "text"sv || kind == "group"sv || kind == "edgeLabel"sv || kind == "image"sv;
    }

    static uint32_t PaperOf(const Cell& cell)
    {
        const Style& style = cell.style;
        const uint32_t usual = IsPlain(cell.kind) || IsPlain(style.Name()) ? 0 : kWhite;
        return WithOpacity(style.Color("fillColor", usual),
                           style.Number("fillOpacity", 100) * style.Number("opacity", 100) / 100);
    }

    static Pen PenOf(const Cell& cell)
    {
        const Style& style = cell.style;
        const uint32_t usual = IsPlain(cell.kind) || IsPlain(style.Name()) ? 0 : kBlack;
        const float opacity = style.Number("strokeOpacity", 100) * style.Number("opacity", 100) / 100;
        const bool isLine = cell.kind == "line"sv;
        Pen pen{.color = WithOpacity(style.Color("strokeColor", usual), opacity),
                .width = std::clamp(style.Number("strokeWidth", isLine ? 4.0f : 1.0f), 0.0f, 200.0f) * kPixel};
        if (style.Is("dashed"))
        {
            const std::string_view pattern = style["dashPattern"];
            const bool isDotted = pattern.starts_with("1 "sv) || pattern.starts_with("0"sv);
            pen.dashes = isDotted ? Pen::Dashes::Dots : Pen::Dashes::Dashes;
        }
        return pen;
    }

    // "mxgraph.flowchart.decision" is a decision.
    static std::string_view LastOf(std::string_view name) noexcept
    {
        const size_t point = name.rfind('.');
        return point == name.npos ? name : name.substr(point + 1);
    }

    static std::string_view OutlineOf(const Cell& cell)
    {
        const auto* const known = std::ranges::find(kShapes, LastOf(cell.kind), &KnownShape::name);
        if (known != std::end(kShapes))
        {
            return known->outline;
        }
        const std::string_view perimeter = cell.style["perimeter"];
        return perimeter == "ellipsePerimeter"sv   ? "ellipse"sv
               : perimeter == "rhombusPerimeter"sv ? "diamond"sv
               : cell.style.Is("rounded")          ? "roundRect"sv
                                                   : "rect"sv;
    }

    void DrawBox(const Cell& cell)
    {
        const Style& style = cell.style;
        const Frame& frame = cell.frame;
        const std::string_view kind = cell.kind;
        const uint32_t paper = PaperOf(cell);
        const Pen pen = PenOf(cell);
        const float angle = style.Number("rotation");
        const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        if (kind.starts_with("stencil("sv))
        {
            const std::string text = Stencil::Unpack(kind.substr(8));
            try
            {
                Stencil(m_canvas, frame, paper, pen, Rotation(angle, middle)).Draw(Xml::Parse(text));
                return;
            }
            CATCH_LOG(); // It is a box, then.
        }
        if (kind == "line"sv)
        {
            const bool isUpright = style["direction"] == "south"sv || style["direction"] == "north"sv;
            m_canvas.AddConnection({.places = isUpright
                                                  ? std::vector<Point>{{middle.x, frame.top}, {middle.x, frame.bottom}}
                                                  : std::vector<Point>{{frame.left, middle.y}, {frame.right, middle.y}},
                                    .pen = pen});
            return;
        }
        if (const std::string_view image = style["image"]; !image.empty())
        {
            DrawImage(cell, image, paper, pen);
            return;
        }
        if (kind == "partialRectangle"sv || kind == "tableRow"sv)
        {
            m_canvas.AddBox(frame, {.paint = {.color = paper}});
            DrawSides(cell, pen);
            return;
        }
        if (kind == "swimlane"sv || kind == "table"sv)
        {
            DrawLane(cell, paper, pen);
            return;
        }
        if (kind == "umlActor"sv)
        {
            DrawPerson(frame, paper, pen);
            return;
        }
        if (kind == "umlLifeline"sv)
        {
            const float size = std::min(style.Number("size", 40) * kPixel, frame.Height());
            m_canvas.AddConnection({.places = {{middle.x, frame.top + size}, {middle.x, frame.bottom}},
                                    .pen = {.color = pen.color, .width = pen.width, .dashes = Pen::Dashes::Dashes}});
            m_canvas.AddBox({frame.left, frame.top, frame.right, frame.top + size},
                            {.paint = {.color = paper}, .pen = pen});
            return;
        }
        BoxLook look{
            .outline = std::string(OutlineOf(cell)), .paint = MakePaint(style, paper), .pen = pen, .angle = angle};
        const std::string_view direction = style["direction"];
        look.quarters = direction == "south"sv ? 1 : direction == "west"sv ? 2 : direction == "north"sv ? 3 : 0;
        if (kind == "triangle"sv)
        {
            look.quarters = (look.quarters + 1) % 4; // This one looks to the right.
        }
        SetNumbers(style, frame, look);
        const bool isIcon = LastOf(kind) == "resourceIcon"sv || LastOf(kind) == "productIcon"sv;
        m_canvas.AddBox(frame, look);
        if (isIcon)
        {
            DrawNameOfIcon(style, frame);
        }
        if (kind == "doubleEllipse"sv || kind == "endState"sv || style.Is("double"))
        {
            const float inside = 3 * kPixel + pen.width;
            look.paint = kind == "endState"sv ? Paint{.color = pen.color} : Paint();
            m_canvas.AddBox({frame.left + inside, frame.top + inside, frame.right - inside, frame.bottom - inside},
                            look);
        }
    }

    static Paint MakePaint(const Style& style, uint32_t paper)
    {
        Paint paint{.color = paper};
        const uint32_t other = paper != 0 ? style.Color("gradientColor") : 0;
        if (other != 0)
        {
            const std::string_view way = style["gradientDirection"];
            paint.stops = {{0, paper}, {1, WithOpacity(other, static_cast<float>(paper >> 24) / 2.55f)}};
            paint.angle = way == "east"sv ? 0.0f : way == "west"sv ? 180.0f : way == "north"sv ? 270.0f : 90.0f;
        }
        return paint;
    }

    static void SetNumbers(const Style& style, const Frame& frame, BoxLook& look)
    {
        const float shorter = std::max(std::min(frame.Width(), frame.Height()), 0.001f);
        const float size = style.Number("size", -1);
        const float share = size < 0 ? size : size <= 1 ? size : size * kPixel / shorter;
        if (look.outline == "roundRect")
        {
            const float arc = style.Number("arcSize", style.Is("absoluteArcSize") ? 20.0f : 15.0f);
            look.numbers["adj"] = std::min(style.Is("absoluteArcSize") ? arc * kPixel / 2 / shorter : arc / 100, 0.5f);
        }
        else if (share >= 0 && (look.outline == "parallelogram" || look.outline == "trapezoid" ||
                                look.outline == "hexagon" || look.outline == "chevron"))
        {
            look.numbers["adj"] =
                std::min(size <= 1 ? size * frame.Width() / shorter : share, 0.5f * frame.Width() / shorter);
        }
        else if (look.outline == "can")
        {
            const float cap = size > 1 ? size * kPixel : std::min(8.0f, 0.15f * frame.Height());
            look.numbers["adj"] = std::min(2 * cap / shorter, 0.5f);
        }
        else if (look.outline == "foldedCorner")
        {
            look.numbers["adj"] = std::min(share > 0 ? share : 0.2f, 0.5f);
        }
    }

    // The pictures of the libraries are not there, but many of them have short names, such as EC2.
    void DrawNameOfIcon(const Style& style, const Frame& frame)
    {
        std::string name(LastOf(style["resIcon"].empty() ? style["prIcon"] : style["resIcon"]));
        constexpr size_t kLongest = 4;
        if (name.empty() || name.size() > kLongest)
        {
            return;
        }
        std::ranges::transform(name, name.begin(),
                               [](unsigned char letter) { return static_cast<char>(toupper(letter)); });
        const Letters letters = {.font = L"Segoe UI", .size = 0.32f * frame.Height(), .color = kWhite, .isBold = true};
        m_canvas.AddText([=](float) { return MakeLines(ToWide(name.c_str()), letters, Side::Middle); },
                         {.frame = frame, .isWrapped = false});
    }

    void DrawImage(const Cell& cell, std::string_view image, uint32_t paper, const Pen& pen)
    {
        const Style& style = cell.style;
        Frame frame = cell.frame;
        if (cell.kind == "label"sv || cell.kind == "rect"sv || cell.kind.empty())
        {
            // It is only a small one next to the text.
            m_canvas.AddBox(frame, {.outline = std::string(OutlineOf(cell)), .paint = {.color = paper}, .pen = pen});
            const float width = style.Number("imageWidth", 42) * kPixel;
            const float height = style.Number("imageHeight", 42) * kPixel;
            const std::string_view across = style["imageAlign"];
            const std::string_view down = style["imageVerticalAlign"];
            const float left = across == "center"sv  ? (frame.left + frame.right - width) / 2
                               : across == "right"sv ? frame.right - width - 5
                                                     : frame.left + 5;
            const float top = down == "top"sv      ? frame.top + 5
                              : down == "bottom"sv ? frame.bottom - height - 5
                                                   : (frame.top + frame.bottom - height) / 2;
            frame = {left, top, left + width, top + height};
        }
        else
        {
            m_canvas.AddBox(frame, {.paint = {.color = style.Color("imageBackground")},
                                    .pen = {.color = style.Color("imageBorder"), .width = kPixel}});
        }
        std::shared_ptr<const Picture> picture;
        if (image.starts_with("data:"sv) && frame.Width() > 0 && frame.Height() > 0)
        {
            const auto known = m_pictures.find(image);
            picture = known != m_pictures.end() ? known->second : LoadInside(image, 800);
            m_pictures.insert_or_assign(image, picture);
        }
        if (!picture)
        {
            // Something is there, but nobody knows what it looks like.
            const float size = 0.8f * std::min(frame.Width(), frame.Height());
            const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            m_canvas.AddBox({middle.x - size / 2, middle.y - size / 2, middle.x + size / 2, middle.y + size / 2},
                            {.outline = "roundRect",
                             .paint = {.color = 0xffdbe7f5},
                             .pen = {.color = 0xff8fb0d6, .width = kPixel}});
            return;
        }
        if (style.Is("imageAspect", true))
        {
            const auto width = static_cast<float>(picture->width);
            const auto height = static_cast<float>(picture->height);
            const float scale = std::min(frame.Width() / width, frame.Height() / height);
            const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            frame = {middle.x - width * scale / 2, middle.y - height * scale / 2, middle.x + width * scale / 2,
                     middle.y + height * scale / 2};
        }
        m_canvas.AddPicture(std::move(picture), frame, style.Number("rotation"), style.Number("opacity", 100) / 100);
    }

    // Only the sides that somebody wants to see
    void DrawSides(const Cell& cell, const Pen& pen)
    {
        const Style& style = cell.style;
        const Frame& frame = cell.frame;
        const std::array<std::tuple<std::string_view, Point, Point>, 4> sides = {{
            {"top", {frame.left, frame.top}, {frame.right, frame.top}},
            {"right", {frame.right, frame.top}, {frame.right, frame.bottom}},
            {"bottom", {frame.left, frame.bottom}, {frame.right, frame.bottom}},
            {"left", {frame.left, frame.top}, {frame.left, frame.bottom}},
        }};
        for (const auto& [name, from, to] : sides)
        {
            if (style.Is(name, true))
            {
                m_canvas.AddConnection({.places = {from, to}, .pen = pen});
            }
        }
    }

    static bool HasTitleAtLeft(const Style& style) { return !style.Is("horizontal", true); }

    // Where the title of something with a title is
    static Frame TitleOf(const Cell& cell)
    {
        const Frame& frame = cell.frame;
        const float size = cell.style.Number("startSize", cell.kind == "table"sv ? 0.0f : 23.0f) * kPixel;
        return HasTitleAtLeft(cell.style)
                   ? Frame{frame.left, frame.top, std::min(frame.left + size, frame.right), frame.bottom}
                   : Frame{frame.left, frame.top, frame.right, std::min(frame.top + size, frame.bottom)};
    }

    void DrawLane(const Cell& cell, uint32_t paper, const Pen& pen)
    {
        const Style& style = cell.style;
        const Frame& frame = cell.frame;
        const Frame title = TitleOf(cell);
        const std::string outline = style.Is("rounded") ? "roundRect" : "rect";
        const float shorter = std::max(std::min(frame.Width(), frame.Height()), 0.001f);
        const float round = std::min(8.0f / shorter, 0.3f);
        m_canvas.AddBox(
            frame,
            {.outline = outline, .numbers = {{"adj", round}}, .paint = {.color = style.Color("swimlaneFillColor")}});
        if (title.Width() > 0 && title.Height() > 0)
        {
            const bool isAll = title.bottom >= frame.bottom && title.right >= frame.right;
            m_canvas.AddBox(title, {.outline = outline == "rect" || isAll ? outline : "round2SameRect",
                                    .paint = MakePaint(style, paper)});
            if (!isAll && style.Is("swimlaneLine", true))
            {
                const std::vector<Point> line =
                    HasTitleAtLeft(style) ? std::vector<Point>{{title.right, title.top}, {title.right, title.bottom}}
                                          : std::vector<Point>{{title.left, title.bottom}, {title.right, title.bottom}};
                m_canvas.AddConnection({.places = line, .pen = pen});
            }
        }
        m_canvas.AddBox(frame, {.outline = outline, .numbers = {{"adj", round}}, .pen = pen});
    }

    // Between its cells, and above them
    void DrawLinesOfTable(const Cell& cell)
    {
        const Style& style = cell.style;
        const Frame& frame = cell.frame;
        const Pen pen = PenOf(cell);
        const Cell* first = nullptr;
        for (const Cell* const row : cell.children)
        {
            first = first || !row->isBox ? first : row;
            if (row->isBox && row != cell.children.back() && style.Is("rowLines", true))
            {
                m_canvas.AddConnection(
                    {.places = {{frame.left, row->frame.bottom}, {frame.right, row->frame.bottom}}, .pen = pen});
            }
        }
        for (const Cell* const column : first&& style.Is("columnLines", true) ? first->children : std::vector<Cell*>())
        {
            if (column != first->children.back())
            {
                m_canvas.AddConnection(
                    {.places = {{column->frame.right, first->frame.top}, {column->frame.right, frame.bottom}},
                     .pen = pen});
            }
        }
    }

    void DrawPerson(const Frame& frame, uint32_t paper, const Pen& pen)
    {
        const float width = frame.Width();
        const float height = frame.Height();
        const float middle = (frame.left + frame.right) / 2;
        m_canvas.AddBox({middle - width / 4, frame.top, middle + width / 4, frame.top + height / 4},
                        {.outline = "ellipse", .paint = {.color = paper}, .pen = pen});
        const auto add = [&](Point from, Point over, Point to) {
            m_canvas.AddConnection({.places = {from, over, to}, .pen = pen});
        };
        const float hip = frame.top + 2 * height / 3;
        const float arms = frame.top + height / 3;
        add({middle, frame.top + height / 4}, {middle, arms}, {middle, hip});
        add({frame.left, arms}, {middle, arms}, {frame.right, arms});
        add({frame.left, frame.bottom}, {middle, hip}, {frame.right, frame.bottom});
    }

    // --- Labels -----------------------------------------------------------------------------------------------------

    static Letters LettersOf(const Style& style, float usual)
    {
        const auto marks = static_cast<int>(style.Number("fontStyle"));
        const std::string font(style["fontFamily"].empty() ? "Helvetica"sv : style["fontFamily"]);
        return {.font = ToWide(font.c_str()),
                .size = std::clamp(style.Number("fontSize", usual), 1.0f, 1000.0f) * kPixel,
                .color = WithOpacity(style.Color("fontColor", kBlack), style.Number("textOpacity", 100)),
                .isBold = (marks & 1) != 0,
                .isItalic = (marks & 2) != 0,
                .isUnderlined = (marks & 4) != 0};
    }

    // Words between percent signs can stand for one of the details, also of what contains the cell.
    static std::string FillIn(const Cell& cell)
    {
        std::string text(cell.label);
        if (!cell.details || (*cell.details)["placeholders"] != "1"sv)
        {
            return text;
        }
        for (size_t begin = text.find('%'); begin != text.npos;)
        {
            const size_t end = text.find('%', begin + 1);
            const std::string name = end == text.npos ? "" : text.substr(begin + 1, end - begin - 1);
            std::string_view value;
            for (const Cell* each = &cell; each && value.empty() && !name.empty(); each = each->parent)
            {
                value = each->details ? (*each->details)[name] : value;
            }
            if (value.empty())
            {
                begin = end;
                continue;
            }
            text.replace(begin, end + 1 - begin, value);
            begin = text.find('%', begin + value.size());
        }
        return text;
    }

    // Labels are either plain, or written like websites.
    Canvas::TextMaker MakerOf(const Cell& cell, Side side, float usualSize) const
    {
        const Style& style = cell.style;
        const std::wstring text = FromXml(FillIn(cell));
        Letters letters = LettersOf(style, usualSize);
        letters.isBold |= cell.kind == "swimlane"sv && style["fontStyle"].empty();
        if (!style.Is("html"))
        {
            return [=](float) { return MakeLines(text, letters, side); };
        }
        const std::string_view align = side == Side::Left ? "left" : side == Side::Right ? "right" : "center";
        const std::string page = std::format(
            "<div style=\"font-family:{};font-size:{:.2f}pt;color:#{:06x};text-align:{};{}{}\">{}</div>",
            ToUtf8(letters.font), letters.size, letters.color & 0xffffff, align,
            letters.isBold ? "font-weight:bold;" : "", letters.isItalic ? "font-style:italic;" : "", ToUtf8(text));
        return [=](float width) {
            return ReadWebPage(
                {.text = page, .width = width, .find = [](std::string_view address) { return LoadInside(address); }});
        };
    }

    static bool HasText(std::string_view label)
    {
        // The names of elements are no text.
        bool isInside = false;
        for (const wchar_t letter : FromXml(label))
        {
            isInside = letter == L'<' || (isInside && letter != L'>');
            if (!isInside && letter != L'>' && !iswspace(letter))
            {
                return true;
            }
        }
        return label.find("img"sv) != label.npos;
    }

    void DrawLabel(const Cell& cell)
    {
        const Style& style = cell.style;
        if (!HasText(cell.label) || style.Is("noLabel"))
        {
            return;
        }
        const bool isText = cell.kind == "text"sv || style.Name() == "text"sv;
        const bool isImage = cell.kind == "image"sv || style.Name() == "image"sv;
        const bool isLane = cell.kind == "swimlane"sv || cell.kind == "table"sv;
        const std::string_view align = style["align"].empty() ? (isText ? "left"sv : "center"sv) : style["align"];
        const std::string_view down = !style["verticalAlign"].empty()               ? style["verticalAlign"]
                                      : isText || isImage || cell.kind == "group"sv ? "top"sv
                                                                                    : "middle"sv;
        const Side side = align == "left"sv ? Side::Left : align == "right"sv ? Side::Right : Side::Middle;
        TextPlace place{.frame = isLane ? TitleOf(cell) : cell.frame,
                        .across = side,
                        .down = down == "top"sv      ? Side::Left
                                : down == "bottom"sv ? Side::Right
                                                     : Side::Middle,
                        .paper = style.Color("labelBackgroundColor"),
                        .angle = style.Number("rotation"),
                        .isWrapped = style["whiteSpace"] == "wrap"sv};
        if (cell.kind == "umlLifeline"sv)
        {
            place.frame.bottom = std::min(place.frame.top + style.Number("size", 40) * kPixel, place.frame.bottom);
        }
        // It can also be beside, above or below the box.
        const float width = cell.frame.Width();
        const float height = cell.frame.Height();
        const std::string_view beside = style["labelPosition"];
        std::string_view below = style["verticalLabelPosition"];
        below = below.empty() && isImage ? "bottom"sv : below;
        place.frame = place.frame.Moved(beside == "left"sv    ? -width
                                        : beside == "right"sv ? width
                                                              : 0,
                                        below == "top"sv      ? -height
                                        : below == "bottom"sv ? height
                                                              : 0);
        const float around = style.Number("spacing", 2) * kPixel;
        const auto space = [&](std::string_view name) { return around + style.Number(name) * kPixel; };
        place.frame = {place.frame.left + space("spacingLeft"), place.frame.top + space("spacingTop"),
                       place.frame.right - space("spacingRight"), place.frame.bottom - space("spacingBottom")};
        if (HasTitleAtLeft(style) && cell.kind != "tableRow"sv)
        {
            // It goes from the bottom to the top.
            const Frame& frame = place.frame;
            const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
            place.frame = {middle.x - frame.Height() / 2, middle.y - frame.Width() / 2, middle.x + frame.Height() / 2,
                           middle.y + frame.Width() / 2};
            place.angle -= 90;
        }
        m_canvas.AddText(MakerOf(cell, side, 12), place);
    }

    void DrawLabelOfLine(const Cell& label, const Cell& line)
    {
        if (line.route.empty() || !HasText(label.label))
        {
            return;
        }
        const Xml& geometry = *label.geometry;
        const Point offset = OffsetOf(geometry);
        Point place = AlongRoute(line.route, (1 + ToNumber(geometry["x"])) / 2);
        // The second number is how far away it is.
        const Point next = AlongRoute(line.route, (1 + ToNumber(geometry["x"])) / 2 + 0.01f);
        const float length = std::hypot(next.x - place.x, next.y - place.y);
        const float away = ToNumber(geometry["y"]) * kPixel;
        const Point across = length > 0 ? Point{(next.y - place.y) / length, (place.x - next.x) / length} : Point();
        place = {place.x + offset.x + across.x * away, place.y + offset.y + across.y * away};
        const std::string_view align = label.style["align"];
        const std::string_view down = label.style["verticalAlign"];
        const Side side = align == "left"sv ? Side::Left : align == "right"sv ? Side::Right : Side::Middle;
        m_canvas.AddText(MakerOf(label, side, 11), {.frame = {place.x, place.y, place.x, place.y},
                                                    .across = side,
                                                    .down = down == "top"sv      ? Side::Left
                                                            : down == "bottom"sv ? Side::Right
                                                                                 : Side::Middle,
                                                    .paper = label.style.Color("labelBackgroundColor", kWhite),
                                                    .isWrapped = false});
    }

    // --- Lines ------------------------------------------------------------------------------------------------------

    // Null if it ends at a place. If the box is hidden, it is the one around it.
    const Cell* EndOf(const Cell& line, std::string_view name, bool& isHidden) const
    {
        const auto found = m_known.find((*line.element)[name]);
        const Cell* cell = found != m_known.end() && found->second->isBox ? found->second : nullptr;
        const bool isSomewhere = cell != nullptr;
        for (int depth = 0; cell && !(cell->isSeen && cell->isBox); ++depth)
        {
            cell = depth < kDeepest ? cell->parent : nullptr;
        }
        isHidden |= isSomewhere && !cell;
        return cell;
    }

    // Lines go to the middle of those who take part in a talk.
    static Frame EdgesOf(const Cell& box) noexcept
    {
        const Frame& frame = box.frame;
        const float middle = (frame.left + frame.right) / 2;
        return box.kind == "umlLifeline"sv ? Frame{middle, frame.top, middle, frame.bottom} : frame;
    }

    // Where it leaves the box. The style can say so, or where it goes to does.
    static End LeaveFrom(const Cell& box, const Style& style, std::string_view prefix, Point next, const Frame* other)
    {
        const Frame frame = EdgesOf(box);
        const std::string name(prefix);
        const std::string_view x = style[name + "X"];
        const std::string_view y = style[name + "Y"];
        if (!x.empty() && !y.empty())
        {
            const float across = ToNumber(x);
            const float down = ToNumber(y);
            const Point place = {frame.left + across * frame.Width() + style.Number(name + "Dx") * kPixel,
                                 frame.top + down * frame.Height() + style.Number(name + "Dy") * kPixel};
            const Point way = across <= 0   ? Point{-1, 0}
                              : across >= 1 ? Point{1, 0}
                              : down <= 0   ? Point{0, -1}
                                            : Point{0, 1};
            return {place, way};
        }
        const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        // Straight ahead, if both boxes are next to each other
        const float low = other ? std::max(frame.left, other->left) : next.x;
        const float high = other ? std::min(frame.right, other->right) : next.x;
        const float top = other ? std::max(frame.top, other->top) : next.y;
        const float bottom = other ? std::min(frame.bottom, other->bottom) : next.y;
        const bool isBelow = low <= high && low >= frame.left && high <= frame.right && frame.left < frame.right;
        const bool isBeside = top <= bottom && top >= frame.top && bottom <= frame.bottom;
        const bool isAcross = !isBelow && (isBeside || std::abs(next.x - middle.x) > std::abs(next.y - middle.y));
        const Point way =
            isAcross ? Point{next.x > middle.x ? 1.0f : -1.0f, 0} : Point{0, next.y > middle.y ? 1.0f : -1.0f};
        const Point place = {isAcross  ? (way.x > 0 ? frame.right : frame.left)
                             : isBelow ? (low + high) / 2
                                       : middle.x,
                             isAcross ? (isBeside ? (top + bottom) / 2 : middle.y)
                                      : (way.y > 0 ? frame.bottom : frame.top)};
        return {place, way};
    }

    void DrawLine(Cell& line)
    {
        const Style& style = line.style;
        const Xml& geometry = *line.geometry;
        const Point origin =
            line.parent && line.parent->isBox ? Point{line.parent->frame.left, line.parent->frame.top} : Point();
        const auto toPoint = [&](const Xml& point) {
            return Point{origin.x + ToNumber(point["x"]) * kPixel, origin.y + ToNumber(point["y"]) * kPixel};
        };
        std::optional<Point> first;
        std::optional<Point> last;
        std::vector<Point> through;
        for (const Xml& item : geometry.Items())
        {
            if (item["as"] == "points"sv)
            {
                std::ranges::transform(item.Items(), std::back_inserter(through), toPoint);
            }
            else if (item["as"] == "sourcePoint"sv)
            {
                first = toPoint(item);
            }
            else if (item["as"] == "targetPoint"sv)
            {
                last = toPoint(item);
            }
        }
        bool isHidden = false;
        const Cell* const source = EndOf(line, "source", isHidden);
        const Cell* const target = EndOf(line, "target", isHidden);
        if (isHidden || (source && source == target && through.empty()) || (!source && !first) || (!target && !last))
        {
            return;
        }
        const auto middleOf = [](const Cell& cell) {
            return Point{(cell.frame.left + cell.frame.right) / 2, (cell.frame.top + cell.frame.bottom) / 2};
        };
        const Point begin = source ? middleOf(*source) : *first;
        const Point end = target ? middleOf(*target) : *last;
        const std::string_view way = style["edgeStyle"];
        const bool isAlongAxes = way == "orthogonalEdgeStyle"sv || way == "elbowEdgeStyle"sv ||
                                 way == "segmentEdgeStyle"sv || way == "entityRelationEdgeStyle"sv ||
                                 way == "sideToSideEdgeStyle"sv || way == "topToBottomEdgeStyle"sv;
        const auto leave = [&](const Cell* box, std::string_view prefix, Point place, Point next, const Cell* other) {
            if (!box)
            {
                const bool isAcross = std::abs(next.x - place.x) > std::abs(next.y - place.y);
                return End{place, isAcross ? Point{next.x > place.x ? 1.0f : -1.0f, 0}
                                           : Point{0, next.y > place.y ? 1.0f : -1.0f}};
            }
            const bool isKnown = !style[std::string(prefix) + "X"].empty();
            if (isAlongAxes || isKnown)
            {
                return LeaveFrom(*box, style, prefix, next, through.empty() && other ? &other->frame : nullptr);
            }
            return End{LeaveBox(box->frame, OutlineOf(*box), next), {}};
        };
        const End from = leave(source, "exit", begin, through.empty() ? end : through.front(), target);
        const End to = leave(target, "entry", end, through.empty() ? begin : through.back(), source);
        if (isAlongAxes)
        {
            line.route = GoAround(from, to, through);
        }
        else
        {
            line.route = {from.place};
            line.route.insert(line.route.end(), through.begin(), through.end());
            line.route.push_back(to.place);
        }
        Connection connection{
            .places = line.route,
            .pen = PenOf(line),
            .corners = style.Is("curved")          ? Connection::Corners::Curved
                       : style.Is("rounded", true) ? Connection::Corners::Round
                                                   : Connection::Corners::Sharp,
            .first = ToTip(style["startArrow"].empty() ? "none"sv : style["startArrow"], style.Is("startFill", true)),
            .last = ToTip(style["endArrow"].empty() ? "classic"sv : style["endArrow"], style.Is("endFill", true))};
        if (line.kind == "flexArrow"sv || line.kind == "arrow"sv)
        {
            connection.pen.width = 6; // It is wide and hollow, which does not make a difference if it is small.
        }
        m_canvas.AddConnection(std::move(connection));
        DrawLabelOfLine(line, line);
    }

    const Xml& m_model;
    std::vector<Cell> m_cells;
    std::map<std::string_view, Cell*> m_known;
    std::map<std::string_view, std::shared_ptr<const Picture>> m_pictures;
    Canvas m_canvas;
};

} // namespace

bool IsGraphModel(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view root = NameOfRoot({reinterpret_cast<const char*>(beginning.data()), beginning.size()});
    return root == "mxfile"sv || root == "mxGraphModel"sv;
}

std::unique_ptr<PictureReader> OpenGraphModel(const std::vector<uint8_t>& file)
{
    constexpr size_t kMostElements = 1'000'000;
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()}, kMostElements);
    if (root.Name() == "mxGraphModel"sv)
    {
        std::unique_ptr<PictureReader> page = GraphModel(root).Draw();
        THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !page);
        return page;
    }
    for (const Xml& diagram : root.Items())
    {
        const Xml& model = diagram.Find("mxGraphModel");
        if (!model.IsNothing())
        {
            if (std::unique_ptr<PictureReader> page = GraphModel(model).Draw())
            {
                return page;
            }
            continue;
        }
        // It can also be packed, and written like an address before that.
        constexpr size_t kLongest = 100 << 20;
        const std::vector<uint8_t> packed = FromBase64(diagram.Text());
        const std::vector<uint8_t> unpacked = UnpackBare(packed, kLongest);
        if (!unpacked.empty())
        {
            const std::string text = FromPercent({reinterpret_cast<const char*>(unpacked.data()), unpacked.size()});
            const Xml inside = Xml::Parse(text, kMostElements);
            if (std::unique_ptr<PictureReader> page = GraphModel(inside).Draw())
            {
                return page;
            }
        }
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

} // namespace lc
