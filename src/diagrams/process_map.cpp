#include "pch.h"

#include "common/xml.h"
#include "diagrams/canvas.h"
#include "diagrams/process_map.h"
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
constexpr uint32_t kWhite = 0xffffffff;
constexpr uint32_t kDark = 0xff22242a;

float ToLength(std::string_view text) noexcept
{
    float number = 0;
    std::from_chars(text.data(), text.data() + text.size(), number);
    return std::isfinite(number) ? number * kPixel : 0;
}

class ProcessMap
{
public:
    explicit ProcessMap(const Xml& root) : m_root(root) { FindNames(root, 0); }

    std::unique_ptr<PictureReader> Draw()
    {
        for (const Xml& item : m_root.Items())
        {
            if (item.Name() == "BPMNDiagram"sv && m_canvas.IsEmpty())
            {
                DrawPlane(item.Find("BPMNPlane"));
            }
        }
        return m_canvas.Finish();
    }

private:
    void FindNames(const Xml& element, int depth)
    {
        constexpr int kDeepest = 60;
        for (const Xml& item : element.Items())
        {
            if (!item["id"].empty())
            {
                m_known.try_emplace(item["id"], &item);
            }
            if (depth < kDeepest && item.Name() != "BPMNDiagram"sv)
            {
                FindNames(item, depth + 1);
            }
        }
    }

    // Names can have a prefix that says where they are.
    const Xml& Find(std::string_view id) const
    {
        static const Xml nothing;
        auto found = m_known.find(id);
        found = found == m_known.end() ? m_known.find(id.substr(id.find(':') + 1)) : found;
        return found != m_known.end() ? *found->second : nothing;
    }

    void DrawPlane(const Xml& plane)
    {
        // What contains others comes first in most files, but not in all of them.
        for (const int layer : {0, 1, 2, 3})
        {
            for (const Xml& item : plane.Items())
            {
                const Xml& thing = Find(item["bpmnElement"]);
                const std::string_view kind = thing.Name();
                const bool isLine = item.Name() == "BPMNEdge"sv;
                const bool isOpen = kind.ends_with("ubProcess"sv) && item["isExpanded"] != "false"sv;
                const int own = kind == "participant"sv ? 0 : kind == "lane"sv ? 1 : isOpen ? 2 : isLine ? 2 : 3;
                if (own == layer && !thing.IsNothing())
                {
                    isLine ? DrawLine(item, thing) : DrawShape(item, thing, isOpen);
                }
            }
        }
    }

    static Frame ReadBounds(const Xml& bounds) noexcept
    {
        const float x = ToLength(bounds["x"]);
        const float y = ToLength(bounds["y"]);
        return {x, y, x + ToLength(bounds["width"]), y + ToLength(bounds["height"])};
    }

    void AddLabel(const Xml& thing, const TextPlace& place, float size = 9, Side side = Side::Middle)
    {
        const std::string_view name = thing.Name() == "textAnnotation"sv ? thing.Find("text").Text() : thing["name"];
        std::wstring text = FromXml(name);
        if (text.empty())
        {
            return;
        }
        const Letters letters = {.font = L"Arial", .size = size, .color = kDark};
        m_canvas.AddText([=](float) { return MakeLines(text, letters, side); }, place);
    }

    void DrawShape(const Xml& shape, const Xml& thing, bool isOpen)
    {
        const std::string_view kind = thing.Name();
        const Frame frame = ReadBounds(shape.Find("Bounds"));
        const uint32_t stroke = ColorFromCss(shape["stroke"].empty() ? shape["border-color"] : shape["stroke"]);
        const uint32_t fill = ColorFromCss(shape["fill"].empty() ? shape["background-color"] : shape["fill"]);
        Pen pen{.color = stroke != 0 ? stroke : kDark, .width = 1.2f};
        const Paint paint = {.color = fill != 0 ? fill : kWhite};
        const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        const auto isLike = [&](std::string_view end) { return kind.ends_with(end); };
        if (kind == "participant"sv || kind == "lane"sv)
        {
            const bool isUpright = shape["isHorizontal"] == "false"sv;
            constexpr float kTitle = 30 * kPixel;
            m_canvas.AddBox(frame, {.paint = {.color = fill}, .pen = pen});
            if (isUpright)
            {
                const Frame title = {frame.left, frame.top, frame.right, frame.top + kTitle};
                m_canvas.AddBox(title, {.pen = pen});
                AddLabel(thing, {.frame = title});
                return;
            }
            // The title goes up.
            m_canvas.AddBox({frame.left, frame.top, frame.left + kTitle, frame.bottom}, {.pen = pen});
            const Point place = {frame.left + kTitle / 2, middle.y};
            AddLabel(thing, {.frame = {place.x - frame.Height() / 2, place.y - kTitle / 2, place.x + frame.Height() / 2,
                                       place.y + kTitle / 2},
                             .angle = -90});
        }
        else if (isLike("Event"sv))
        {
            const bool isEnd = kind == "endEvent"sv;
            const bool isDouble = !isEnd && kind != "startEvent"sv;
            pen.width = isEnd ? 3.0f : 1.4f;
            m_canvas.AddBox(frame, {.outline = "ellipse", .paint = paint, .pen = pen});
            if (isDouble)
            {
                constexpr float kInside = 2.6f;
                m_canvas.AddBox(
                    {frame.left + kInside, frame.top + kInside, frame.right - kInside, frame.bottom - kInside},
                    {.outline = "ellipse", .pen = pen});
            }
            DrawSign(thing, frame, pen.color);
            AddLabelBeside(shape, thing, frame);
        }
        else if (isLike("Gateway"sv))
        {
            m_canvas.AddBox(frame, {.outline = "diamond", .paint = paint, .pen = pen});
            DrawSignOfGateway(kind, frame, pen.color);
            AddLabelBeside(shape, thing, frame);
        }
        else if (kind == "dataObjectReference"sv || kind == "dataObject"sv || kind == "dataInput"sv ||
                 kind == "dataOutput"sv)
        {
            m_canvas.AddBox(frame, {.outline = "foldedCorner", .numbers = {{"adj", 0.3f}}, .paint = paint, .pen = pen});
            AddLabelBeside(shape, thing, frame);
        }
        else if (kind == "dataStoreReference"sv || kind == "dataStore"sv)
        {
            m_canvas.AddBox(frame, {.outline = "can", .numbers = {{"adj", 0.25f}}, .paint = paint, .pen = pen});
            AddLabelBeside(shape, thing, frame);
        }
        else if (kind == "textAnnotation"sv)
        {
            constexpr float kArm = 8;
            for (const float end : {frame.top, frame.bottom})
            {
                m_canvas.AddConnection(
                    {.places = {{frame.left + kArm, end}, {frame.left, end}, {frame.left, middle.y}}, .pen = pen});
            }
            AddLabel(thing,
                     {.frame = {frame.left + 4, frame.top + 2, frame.right, frame.bottom},
                      .across = Side::Left,
                      .down = Side::Left},
                     9, Side::Left);
        }
        else if (kind == "group"sv)
        {
            pen.dashes = Pen::Dashes::Dashes;
            m_canvas.AddBox(frame, {.outline = "roundRect", .numbers = {{"adj", 0.05f}}, .pen = pen});
        }
        else
        {
            // Something to do
            const float shorter = std::max(std::min(frame.Width(), frame.Height()), 0.001f);
            pen.width = kind == "callActivity"sv ? 3.0f : pen.width;
            m_canvas.AddBox(frame, {.outline = "roundRect",
                                    .numbers = {{"adj", std::min(7.5f / shorter, 0.5f)}},
                                    .paint = paint,
                                    .pen = pen});
            DrawSignOfTask(kind, frame, pen.color);
            const bool isClosed = isLike("ubProcess"sv) && !isOpen;
            if (isClosed)
            {
                // There is more in it.
                constexpr float kSize = 10;
                const Frame sign = {middle.x - kSize / 2, frame.bottom - kSize, middle.x + kSize / 2, frame.bottom};
                m_canvas.AddBox(sign, {.pen = pen});
                m_canvas.AddBox(sign, {.outline = "mathPlus", .paint = {.color = pen.color}});
            }
            constexpr float kInside = 4;
            AddLabel(thing, {.frame = {frame.left + kInside, frame.top + kInside, frame.right - kInside,
                                       frame.bottom - kInside},
                             .down = isOpen ? Side::Left : Side::Middle});
        }
    }

    // Below it, or where somebody has moved it
    void AddLabelBeside(const Xml& shape, const Xml& thing, const Frame& frame)
    {
        constexpr float kWidth = 90 * kPixel;
        const Xml& bounds = shape.Find("BPMNLabel").Find("Bounds");
        const float middle = (frame.left + frame.right) / 2;
        Frame place = {middle - kWidth / 2, frame.bottom + 4, middle + kWidth / 2, frame.bottom + 14};
        if (!bounds.IsNothing())
        {
            const Frame own = ReadBounds(bounds);
            const float width = std::max(own.Width(), kWidth);
            const float center = (own.left + own.right) / 2;
            place = {center - width / 2, own.top, center + width / 2, own.bottom};
        }
        AddLabel(thing, {.frame = place, .down = Side::Left}, 8.3f);
    }

    void DrawLetter(const Frame& frame, uint32_t color, bool isFilled)
    {
        const Pen pen{.color = isFilled ? kWhite : color, .width = 0.9f};
        m_canvas.AddBox(frame, {.paint = {.color = isFilled ? color : 0}, .pen = {.color = color, .width = 0.9f}});
        m_canvas.AddConnection({.places = {{frame.left, frame.top},
                                           {(frame.left + frame.right) / 2, (frame.top + 1.3f * frame.bottom) / 2.3f},
                                           {frame.right, frame.top}},
                                .pen = pen});
    }

    static Frame Inside(const Frame& frame, float width, float height) noexcept
    {
        const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        const float x = frame.Width() * width / 2;
        const float y = frame.Height() * height / 2;
        return {middle.x - x, middle.y - y, middle.x + x, middle.y + y};
    }

    // What an event is about
    void DrawSign(const Xml& event, const Frame& frame, uint32_t color)
    {
        const Pen pen{.color = color, .width = 1};
        const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        const bool isSent = event.Name() == "endEvent"sv || event.Name() == "intermediateThrowEvent"sv;
        for (const Xml& item : event.Items())
        {
            const std::string_view kind = item.Name();
            if (kind == "messageEventDefinition"sv)
            {
                DrawLetter(Inside(frame, 0.55f, 0.4f), color, isSent);
            }
            else if (kind == "timerEventDefinition"sv)
            {
                const Frame clock = Inside(frame, 0.6f, 0.6f);
                m_canvas.AddBox(clock, {.outline = "ellipse", .pen = pen});
                m_canvas.AddConnection(
                    {.places = {{middle.x + clock.Width() * 0.08f, middle.y - clock.Height() * 0.36f},
                                middle,
                                {middle.x + clock.Width() * 0.28f, middle.y}},
                     .pen = pen});
            }
            else if (kind == "signalEventDefinition"sv || kind == "escalationEventDefinition"sv)
            {
                m_canvas.AddBox(Inside(frame, 0.5f, 0.45f),
                                {.outline = "triangle", .paint = {.color = isSent ? color : 0}, .pen = pen});
            }
            else if (kind == "errorEventDefinition"sv)
            {
                m_canvas.AddBox(Inside(frame, 0.5f, 0.55f),
                                {.outline = "lightningBolt", .paint = {.color = isSent ? color : 0}, .pen = pen});
            }
            else if (kind == "terminateEventDefinition"sv)
            {
                m_canvas.AddBox(Inside(frame, 0.6f, 0.6f), {.outline = "ellipse", .paint = {.color = color}});
            }
            else if (kind == "conditionalEventDefinition"sv)
            {
                m_canvas.AddBox(Inside(frame, 0.4f, 0.5f), {.pen = pen});
            }
        }
    }

    void DrawSignOfGateway(std::string_view kind, const Frame& frame, uint32_t color)
    {
        const std::string_view outline = kind == "parallelGateway"sv     ? "mathPlus"sv
                                         : kind == "exclusiveGateway"sv  ? "mathMultiply"sv
                                         : kind == "complexGateway"sv    ? "star8"sv
                                         : kind == "eventBasedGateway"sv ? "pentagon"sv
                                                                         : "ellipse"sv;
        const bool isFilled = outline != "ellipse"sv && outline != "pentagon"sv;
        const float size = isFilled ? 0.7f : 0.45f;
        m_canvas.AddBox(Inside(frame, size, size),
                        {.outline = std::string(outline),
                         .numbers = isFilled ? std::map<std::string_view, float>{{"adj1", 0.11f}}
                                             : std::map<std::string_view, float>(),
                         .paint = {.color = isFilled ? color : 0},
                         .pen = isFilled ? Pen() : Pen{.color = color, .width = outline == "ellipse"sv ? 1.8f : 1.0f}});
    }

    // Who does it, in the corner at the top
    void DrawSignOfTask(std::string_view kind, const Frame& frame, uint32_t color)
    {
        const float left = frame.left + 4;
        const float top = frame.top + 4;
        const Pen pen{.color = color, .width = 0.8f};
        if (kind == "userTask"sv || kind == "manualTask"sv)
        {
            m_canvas.AddBox({left + 2.5f, top, left + 7.5f, top + 5}, {.outline = "ellipse", .pen = pen});
            m_canvas.AddBox({left, top + 5, left + 10, top + 11},
                            {.outline = "round2SameRect", .numbers = {{"adj1", 0.45f}}, .pen = pen});
        }
        else if (kind == "sendTask"sv || kind == "receiveTask"sv)
        {
            DrawLetter({left, top + 1, left + 12, top + 9}, color, kind == "sendTask"sv);
        }
        else if (kind == "serviceTask"sv)
        {
            m_canvas.AddBox({left, top, left + 11, top + 11},
                            {.outline = "star8", .numbers = {{"adj", 0.36f}}, .pen = pen});
            m_canvas.AddBox({left + 3.5f, top + 3.5f, left + 7.5f, top + 7.5f}, {.outline = "ellipse", .pen = pen});
        }
        else if (kind == "scriptTask"sv || kind == "businessRuleTask"sv)
        {
            m_canvas.AddBox({left, top, left + 10, top + 9},
                            {.outline = kind == "scriptTask"sv ? "wave" : "flowChartInternalStorage", .pen = pen});
        }
    }

    void DrawLine(const Xml& edge, const Xml& thing)
    {
        const std::string_view kind = thing.Name();
        const uint32_t stroke = ColorFromCss(edge["stroke"].empty() ? edge["border-color"] : edge["stroke"]);
        Connection line{.pen = {.color = stroke != 0 ? stroke : kDark, .width = 1.2f},
                        .corners = Connection::Corners::Round};
        for (const Xml& item : edge.Items())
        {
            if (item.Name() == "waypoint"sv)
            {
                line.places.push_back({ToLength(item["x"]), ToLength(item["y"])});
            }
        }
        if (line.places.size() < 2)
        {
            return;
        }
        if (kind == "sequenceFlow"sv)
        {
            line.last = Tip::Arrow;
        }
        else if (kind == "messageFlow"sv)
        {
            line.pen.dashes = Pen::Dashes::Dashes;
            line.first = Tip::HollowCircle;
            line.last = Tip::HollowArrow;
        }
        else
        {
            const bool hasDirection = kind.starts_with("data"sv) || thing["associationDirection"] == "One"sv;
            line.pen.dashes = Pen::Dashes::Dots;
            line.last = hasDirection ? Tip::TwoLines : Tip::None;
        }
        const std::vector<Point> places = line.places;
        m_canvas.AddConnection(std::move(line));
        const Xml& bounds = edge.Find("BPMNLabel").Find("Bounds");
        const size_t half = places.size() / 2;
        const Point middle = {(places[half - 1].x + places[half].x) / 2, (places[half - 1].y + places[half].y) / 2};
        const Frame place =
            bounds.IsNothing() ? Frame{middle.x, middle.y - 7, middle.x, middle.y - 7} : ReadBounds(bounds);
        AddLabel(thing, {.frame = place, .isWrapped = false}, 8.3f);
    }

    const Xml& m_root;
    std::map<std::string_view, const Xml*> m_known;
    Canvas m_canvas;
};

} // namespace

bool IsProcessMap(std::span<const uint8_t> beginning) noexcept
{
    const std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    return NameOfRoot(text) == "definitions"sv && text.find("omg.org/spec/BPMN"sv) != text.npos;
}

std::unique_ptr<PictureReader> OpenProcessMap(const std::vector<uint8_t>& file)
{
    const Xml root = Xml::Parse({reinterpret_cast<const char*>(file.data()), file.size()});
    return ProcessMap(root).Draw();
}

} // namespace lc
