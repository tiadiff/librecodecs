#include "pch.h"

#include "common/json.h"
#include "common/text.h"
#include "diagrams/canvas.h"
#include "diagrams/whiteboard.h"
#include "office/shapes.h"
#include "office/web_page.h"

#include <cmath>
#include <map>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;

constexpr float kPixel = 0.75f; // An inch has 96 of them.

float ToNumber(const Json& value, float usual = 0) noexcept
{
    const auto number = static_cast<float>(value.Number(usual));
    return std::isfinite(number) ? number : usual;
}

uint32_t WithOpacity(uint32_t color, float percent) noexcept
{
    const float opacity = static_cast<float>(color >> 24) * std::clamp(percent, 0.0f, 100.0f) / 100;
    return (color & 0xffffff) | static_cast<uint32_t>(opacity + 0.5f) << 24;
}

// Fills an area with thin lines.
std::shared_ptr<const Picture> MakeHatching(uint32_t color, bool isCrossed)
{
    constexpr int kSize = 16;
    Picture picture{.width = kSize, .height = kSize, .hasAlpha = true};
    for (int y = 0; y < kSize; ++y)
    {
        for (int x = 0; x < kSize; ++x)
        {
            const int one = (x + y) % kSize;
            const int other = (x - y + kSize) % kSize;
            const int away = std::min({one, kSize - one, isCrossed ? other : kSize, isCrossed ? kSize - other : kSize});
            const uint32_t opacity = (color >> 24) * (away == 0 ? 4u : away == 1 ? 3u : away == 2 ? 1u : 0u) / 4;
            const auto add = [&](uint32_t value) { picture.pixels.push_back(static_cast<uint8_t>(value)); };
            add(color);
            add(color >> 8);
            add(color >> 16);
            add(opacity);
        }
    }
    return std::make_shared<const Picture>(std::move(picture));
}

Tip ToTip(std::string_view name) noexcept
{
    constexpr std::pair<std::string_view, Tip> kTips[] = {
        {"arrow", Tip::TwoLines},
        {"triangle", Tip::Arrow},
        {"triangle_outline", Tip::HollowArrow},
        {"dot", Tip::Circle},
        {"circle", Tip::Circle},
        {"circle_outline", Tip::HollowCircle},
        {"diamond", Tip::Diamond},
        {"diamond_outline", Tip::HollowDiamond},
        {"bar", Tip::Bar},
        {"crowfoot_one", Tip::Bar},
        {"crowfoot_many", Tip::Fork},
        {"crowfoot_one_or_many", Tip::Fork},
    };
    const auto* const found = std::ranges::find(kTips, name, &std::pair<std::string_view, Tip>::first);
    return found != std::end(kTips) ? found->second : Tip::None;
}

class Whiteboard
{
public:
    explicit Whiteboard(const Json& scene) : m_scene(scene) {}

    std::unique_ptr<PictureReader> Draw()
    {
        for (const Json& element : m_scene["elements"].Items())
        {
            if (!element["isDeleted"].IsTrue())
            {
                DrawElement(element);
            }
        }
        const uint32_t paper = ColorFromCss(m_scene["appState"]["viewBackgroundColor"].Text());
        return m_canvas.Finish(paper != 0 ? paper : 0xffffffff);
    }

private:
    void DrawElement(const Json& element)
    {
        const std::string_view kind = element["type"].Text();
        const float x = ToNumber(element["x"]) * kPixel;
        const float y = ToNumber(element["y"]) * kPixel;
        const Frame frame = {x, y, x + ToNumber(element["width"]) * kPixel, y + ToNumber(element["height"]) * kPixel};
        const float angle = ToNumber(element["angle"]) * 180 / std::numbers::pi_v<float>;
        const float opacity = ToNumber(element["opacity"], 100);
        const std::string_view style = element["strokeStyle"].Text();
        const std::string_view color = element["strokeColor"].Text();
        const Pen pen{.color = WithOpacity(color.empty() ? 0xff1e1e1e : ColorFromCss(color), opacity),
                      .width = std::clamp(ToNumber(element["strokeWidth"], 1), 0.0f, 100.0f) * kPixel,
                      .dashes = style == "dashed"sv   ? Pen::Dashes::Dashes
                                : style == "dotted"sv ? Pen::Dashes::Dots
                                                      : Pen::Dashes::None,
                      .isRound = true};
        const Paint paint = ReadPaint(element, opacity);
        if (kind == "rectangle"sv || kind == "diamond"sv || kind == "ellipse"sv || kind == "embeddable"sv ||
            kind == "iframe"sv)
        {
            const bool isRound = kind == "rectangle"sv && (!element["roundness"]["type"].IsNothing() ||
                                                           element["strokeSharpness"].Text() == "round"sv);
            const float shorter = std::max(std::min(frame.Width(), frame.Height()), 0.001f);
            m_canvas.AddBox(frame, {.outline = kind == "ellipse"sv   ? "ellipse"
                                               : kind == "diamond"sv ? "diamond"
                                               : isRound             ? "roundRect"
                                                                     : "rect",
                                    .numbers = {{"adj", std::min(0.25f, 32 * kPixel / shorter)}},
                                    .paint = paint,
                                    .pen = pen,
                                    .angle = angle});
        }
        else if (kind == "line"sv || kind == "arrow"sv || kind == "freedraw"sv || kind == "draw"sv)
        {
            DrawLine(element, kind, frame, angle, pen, paint);
        }
        else if (kind == "text"sv)
        {
            DrawText(element, frame, angle, pen.color);
        }
        else if (kind == "image"sv)
        {
            const std::string_view address = m_scene["files"][element["fileId"].Text()]["dataURL"].Text();
            const auto known = m_pictures.find(address);
            std::shared_ptr<const Picture> picture = known != m_pictures.end() ? known->second : LoadInside(address);
            m_pictures.insert_or_assign(address, picture);
            if (picture)
            {
                m_canvas.AddPicture(std::move(picture), frame, angle, opacity / 100);
            }
        }
        else if (kind == "frame"sv || kind == "magicframe"sv)
        {
            constexpr uint32_t kGray = 0xffbbbbbb;
            m_canvas.AddBox(
                frame, {.outline = "roundRect", .numbers = {{"adj", 0.02f}}, .pen = {.color = kGray, .width = 1.5f}});
            const std::wstring name = ToWide(FromJson(element["name"].Text()).c_str());
            const Letters letters = {.font = L"Segoe UI", .size = 10.5f, .color = 0xff777777};
            if (!name.empty() && name != L"null")
            {
                m_canvas.AddText([=](float) { return MakeLines(name, letters, Side::Left); },
                                 {.frame = {frame.left, frame.top - 18, frame.right, frame.top - 4},
                                  .across = Side::Left,
                                  .isWrapped = false});
            }
        }
    }

    static Paint ReadPaint(const Json& element, float opacity)
    {
        const uint32_t color = WithOpacity(ColorFromCss(element["backgroundColor"].Text()), opacity);
        const std::string_view style = element["fillStyle"].Text();
        if (color >> 24 == 0 || style == "solid"sv)
        {
            return {.color = color};
        }
        constexpr float kTile = 0.45f;
        return {.picture = MakeHatching(color, style == "cross-hatch"sv), .tile = kTile};
    }

    void DrawLine(const Json& element, std::string_view kind, const Frame& frame, float angle, Pen pen,
                  const Paint& paint)
    {
        std::vector<Point> places;
        for (const Json& point : element["points"].Items())
        {
            places.push_back(
                {frame.left + ToNumber(point[size_t{0}]) * kPixel, frame.top + ToNumber(point[1]) * kPixel});
        }
        if (places.empty())
        {
            return;
        }
        // The place of the first one is that of the whole, but others can be to the left of it.
        const auto [left, right] = std::ranges::minmax(places, {}, &Point::x);
        const auto [top, bottom] = std::ranges::minmax(places, {}, &Point::y);
        const D2D1::Matrix3x2F turn = Rotation(angle, {(left.x + right.x) / 2, (top.y + bottom.y) / 2});
        std::ranges::for_each(places, [&](Point& place) { place = turn.TransformPoint(place); });
        const D2D1::Matrix3x2F none = D2D1::Matrix3x2F::Identity();
        if (kind == "freedraw"sv || kind == "draw"sv)
        {
            pen.width *= 2.2f; // As wide as a pen is on average. It depends on how hard somebody presses.
            if (places.size() == 1)
            {
                const float half = pen.width / 2;
                m_canvas.AddBox({places[0].x - half, places[0].y - half, places[0].x + half, places[0].y + half},
                                {.outline = "ellipse", .paint = {.color = pen.color}});
                return;
            }
            m_canvas.AddOutline(MakeSmooth(places, false), {}, pen, none);
            return;
        }
        const bool isClosed =
            places.size() > 2 && std::hypot(places[0].x - places.back().x, places[0].y - places.back().y) < 6;
        const bool isRound =
            !element["roundness"]["type"].IsNothing() || element["strokeSharpness"].Text() == "round"sv;
        if (kind == "line"sv)
        {
            m_canvas.AddOutline(MakeSmooth(places, isClosed, isRound), isClosed ? paint : Paint(), pen, none);
            return;
        }
        const bool isAlongAxes = element["elbowed"].IsTrue();
        if (isRound && !isAlongAxes && places.size() > 2)
        {
            // The line goes through its places, and the ends only need to know the direction.
            m_canvas.AddOutline(MakeSmooth(places, false), {}, pen, none);
            const auto addTip = [&](Tip tip, Point end, Point from) {
                const float distance = std::hypot(end.x - from.x, end.y - from.y);
                const float share = distance > 0 ? std::min(0.5f / distance, 1.0f) : 1;
                if (tip != Tip::None)
                {
                    m_canvas.AddConnection(
                        {.places = {{end.x + (from.x - end.x) * share, end.y + (from.y - end.y) * share}, end},
                         .pen = pen,
                         .last = tip});
                }
            };
            addTip(ToTip(element["startArrowhead"].Text()), places[0], places[1]);
            addTip(ToTip(element["endArrowhead"].Text()), places.back(), places[places.size() - 2]);
            return;
        }
        m_canvas.AddConnection({.places = std::move(places),
                                .pen = pen,
                                .corners = isAlongAxes ? Connection::Corners::Round : Connection::Corners::Sharp,
                                .first = ToTip(element["startArrowhead"].Text()),
                                .last = ToTip(element["endArrowhead"].Text())});
    }

    // Goes through all places without a corner.
    static Outline MakeSmooth(const std::vector<Point>& places, bool isClosed, bool isRound = true)
    {
        Outline outline;
        isClosed ? outline.MoveTo(places[0].x, places[0].y) : outline.TraceFrom(places[0].x, places[0].y);
        const auto at = [&](size_t index) { return places[std::min(index, places.size() - 1)]; };
        for (size_t i = 0; i + 1 < places.size(); ++i)
        {
            const Point before = at(i > 0 ? i - 1 : 0);
            const Point from = at(i);
            const Point to = at(i + 1);
            const Point after = at(i + 2);
            if (isRound)
            {
                outline.CurveTo({from.x + (to.x - before.x) / 6, from.y + (to.y - before.y) / 6},
                                {to.x - (after.x - from.x) / 6, to.y - (after.y - from.y) / 6}, to);
            }
            else
            {
                outline.LineTo(to.x, to.y);
            }
        }
        if (isClosed)
        {
            outline.Close();
        }
        return outline;
    }

    void DrawText(const Json& element, const Frame& frame, float angle, uint32_t color)
    {
        const std::wstring text = ToWide(FromJson(element["text"].Text()).c_str());
        const auto font = static_cast<int>(ToNumber(element["fontFamily"], 1));
        const Letters letters = {.font = font == 2 || font == 6 || font == 7 ? L"Segoe UI"
                                         : font == 3 || font == 8            ? L"Consolas"
                                                                             : L"Comic Sans MS",
                                 .size = std::clamp(ToNumber(element["fontSize"], 20), 1.0f, 2000.0f) * kPixel,
                                 .color = color};
        const std::string_view align = element["textAlign"].Text();
        const Side side = align == "center"sv ? Side::Middle : align == "right"sv ? Side::Right : Side::Left;
        m_canvas.AddText([=](float) { return MakeLines(text, letters, side); },
                         {.frame = frame, .across = side, .angle = angle, .isWrapped = false});
    }

    const Json& m_scene;
    std::map<std::string_view, std::shared_ptr<const Picture>> m_pictures;
    Canvas m_canvas;
};

} // namespace

bool IsWhiteboard(std::span<const uint8_t> beginning) noexcept
{
    std::string_view text(reinterpret_cast<const char*>(beginning.data()), beginning.size());
    text.remove_prefix(std::min(text.find_first_not_of("\xef\xbb\xbf \t\r\n"), text.size()));
    const size_t place = text.substr(0, 2000).find("\"excalidraw\""sv);
    return text.starts_with('{') && place != text.npos && text.substr(0, place).find("\"type\""sv) != text.npos;
}

std::unique_ptr<PictureReader> OpenWhiteboard(const std::vector<uint8_t>& file)
{
    const Json scene = Json::Parse({reinterpret_cast<const char*>(file.data()), file.size()});
    return Whiteboard(scene).Draw();
}

} // namespace lc
