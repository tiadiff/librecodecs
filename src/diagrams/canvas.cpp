#include "pch.h"

#include "diagrams/canvas.h"
#include "office/outlines.h"

#include <cmath>
#include <numbers>

#include <wincodec.h>

namespace lc
{

using Point = D2D1_POINT_2F;

namespace
{

Point Between(Point from, Point to, float share) noexcept
{
    return {from.x + (to.x - from.x) * share, from.y + (to.y - from.y) * share};
}

float Distance(Point from, Point to) noexcept
{
    return std::hypot(to.x - from.x, to.y - from.y);
}

Frame Around(const std::vector<Point>& places) noexcept
{
    Frame around = {INFINITY, INFINITY, -INFINITY, -INFINITY};
    for (const Point& place : places)
    {
        around = {std::min(around.left, place.x), std::min(around.top, place.y), std::max(around.right, place.x),
                  std::max(around.bottom, place.y)};
    }
    return around;
}

// The place of a frame after it was turned
Frame Around(const Frame& frame, const D2D1::Matrix3x2F& turn)
{
    return Around({turn.TransformPoint({frame.left, frame.top}), turn.TransformPoint({frame.right, frame.top}),
                   turn.TransformPoint({frame.right, frame.bottom}), turn.TransformPoint({frame.left, frame.bottom})});
}

Point MiddleOf(const Frame& frame) noexcept
{
    return {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
}

Outline ToOutline(const std::vector<Point>& places, Connection::Corners corners)
{
    constexpr float kRound = 7;
    Outline outline;
    outline.TraceFrom(places[0].x, places[0].y);
    for (size_t i = 1; i + 1 < places.size(); ++i)
    {
        const Point corner = places[i];
        if (corners == Connection::Corners::Curved)
        {
            const bool isLast = i + 2 == places.size();
            outline.CurveTo(corner, isLast ? places[i + 1] : Between(corner, places[i + 1], 0.5f));
            continue;
        }
        const float before = Distance(places[i - 1], corner);
        const float after = Distance(corner, places[i + 1]);
        const float round = std::min({kRound, before / 2, after / 2});
        if (corners == Connection::Corners::Round && round > 0)
        {
            const Point begin = Between(corner, places[i - 1], round / before);
            outline.LineTo(begin.x, begin.y);
            outline.CurveTo(corner, Between(corner, places[i + 1], round / after));
        }
        else
        {
            outline.LineTo(corner.x, corner.y);
        }
    }
    if (corners != Connection::Corners::Curved || places.size() == 2)
    {
        outline.LineTo(places.back().x, places.back().y);
    }
    return outline;
}

float LengthOf(Tip tip, float width) noexcept
{
    const float length = 5 + 2.2f * width;
    return tip == Tip::Diamond || tip == Tip::HollowDiamond ? 1.6f * length : length;
}

// How much of the line is behind it
float HiddenBehind(Tip tip, float width) noexcept
{
    switch (tip)
    {
    case Tip::Arrow:
        return 0.7f * LengthOf(tip, width);
    case Tip::HollowArrow:
    case Tip::Circle:
    case Tip::HollowCircle:
    case Tip::Diamond:
    case Tip::HollowDiamond:
        return LengthOf(tip, width);
    default:
        return 0;
    }
}

void DrawTip(PrintedPage& page, Tip tip, Point end, Point from, Pen pen)
{
    const float distance = Distance(from, end);
    if (tip == Tip::None || distance <= 0)
    {
        return;
    }
    const float length = LengthOf(tip, pen.width);
    const Point way = {(end.x - from.x) / distance, (end.y - from.y) / distance};
    const auto at = [&](float back, float side) {
        return Point{end.x - way.x * back - way.y * side, end.y - way.y * back + way.x * side};
    };
    const auto addLines = [](Outline& outline, std::initializer_list<Point> places) {
        for (const Point& place : places)
        {
            &place == places.begin() ? outline.MoveTo(place.x, place.y) : outline.LineTo(place.x, place.y);
        }
    };
    Outline outline;
    const float half = 0.42f * length;
    bool isHollow = false;
    bool isOpen = false;
    switch (tip)
    {
    case Tip::HollowArrow:
        isHollow = true;
        [[fallthrough]];
    case Tip::Arrow:
        addLines(outline, {end, at(length, half), at(length, -half)});
        break;
    case Tip::HollowCircle:
        isHollow = true;
        [[fallthrough]];
    case Tip::Circle:
        AddArc(outline, at(length / 2, 0), length / 2, length / 2, 0, 2 * std::numbers::pi_v<float>, true);
        break;
    case Tip::HollowDiamond:
        isHollow = true;
        [[fallthrough]];
    case Tip::Diamond:
        addLines(outline, {end, at(length / 2, 0.6f * half), at(length, 0), at(length / 2, -0.6f * half)});
        break;
    case Tip::Bar:
        isOpen = true;
        addLines(outline, {at(length, half), at(length, -half)});
        break;
    case Tip::Fork:
        isOpen = true;
        addLines(outline, {at(0, half), at(length, 0), at(0, -half)});
        break;
    default:
        isOpen = true;
        addLines(outline, {at(length, half), end, at(length, -half)});
        break;
    }
    pen.dashes = Pen::Dashes::None;
    if (!isOpen)
    {
        outline.Close();
        page.Fill(outline, {.color = isHollow ? 0xffffffff : pen.color}, {});
    }
    if (isOpen || isHollow)
    {
        page.Draw(std::move(outline), pen);
    }
}

// Draws something with another matrix.
void DrawTurned(PrintedPage& page, const D2D1::Matrix3x2F& turn, const std::function<void()>& draw)
{
    const PrintedPage::Matrix outside = page.Turned();
    page.Turn(turn * *D2D1::Matrix3x2F::ReinterpretBaseType(&outside));
    draw();
    page.Turn(outside);
}

Pen AtLeast(Pen pen, float thinnest) noexcept
{
    pen.width = pen.width > 0 ? std::max(pen.width, thinnest) : 0;
    return pen;
}

} // namespace

void Canvas::Add(const Frame& around, Draw draw)
{
    constexpr size_t kMostThings = 200'000;
    constexpr float kFarAway = 1e6f;
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_things.size() >= kMostThings);
    // Also finds out whether these are numbers.
    const bool isHere = std::abs(around.left) < kFarAway && std::abs(around.right) < kFarAway &&
                        std::abs(around.top) < kFarAway && std::abs(around.bottom) < kFarAway;
    if (isHere)
    {
        m_things.push_back({around, std::move(draw)});
    }
}

void Canvas::AddBox(const Frame& frame, const BoxLook& look)
{
    const Point middle = MiddleOf(frame);
    Frame before = frame; // it was turned
    if (look.quarters % 2 != 0)
    {
        before = {middle.x - frame.Height() / 2, middle.y - frame.Width() / 2, middle.x + frame.Height() / 2,
                  middle.y + frame.Width() / 2};
    }
    NamedOutline named = MakeNamedOutline(look.outline, before, look.numbers);
    const D2D1::Matrix3x2F turn = Rotation(look.angle + 90.0f * static_cast<float>(look.quarters), middle);
    AddOutline(std::move(named.outline), named.isOpen ? Paint() : look.paint, look.pen, turn);
}

void Canvas::AddOutline(Outline outline, const Paint& paint, const Pen& pen, const D2D1::Matrix3x2F& turn)
{
    if (outline.places.empty() || (paint.IsNothing() && pen.IsNothing()))
    {
        return;
    }
    const Frame frame = Around(outline.places);
    Add(Around(frame, turn), [=, outline = std::move(outline)](PrintedPage& page, float thinnest) {
        DrawTurned(page, turn, [&] {
            if (!paint.IsNothing())
            {
                page.Fill(outline, paint, frame);
            }
            page.Draw(outline, AtLeast(pen, thinnest));
        });
    });
}

void Canvas::AddConnection(Connection connection)
{
    std::vector<Point>& places = connection.places;
    const auto tail = std::ranges::unique(places, [](Point a, Point b) { return Distance(a, b) < 0.01f; });
    places.erase(tail.begin(), tail.end());
    if (places.size() < 2)
    {
        return;
    }
    const Frame around = Around(places);
    Add(around, [connection = std::move(connection)](PrintedPage& page, float thinnest) {
        const Pen pen = AtLeast(connection.pen, thinnest);
        std::vector<Point> places = connection.places;
        const auto shorten = [&](Tip tip, Point& end, Point from) {
            const float hidden = HiddenBehind(tip, pen.width);
            const float distance = Distance(end, from);
            end = hidden > 0 && distance > 0 ? Between(end, from, std::min(hidden / distance, 0.95f)) : end;
        };
        shorten(connection.first, places.front(), places[1]);
        shorten(connection.last, places.back(), places[places.size() - 2]);
        page.Draw(ToOutline(places, connection.corners), pen);
        const std::vector<Point>& all = connection.places;
        DrawTip(page, connection.first, all.front(), all[1], pen);
        DrawTip(page, connection.last, all.back(), all[all.size() - 2], pen);
    });
}

void Canvas::AddText(const TextMaker& make, const TextPlace& place)
{
    const Frame& frame = place.frame;
    float width = frame.Width();
    if (!place.isWrapped)
    {
        constexpr float kLongest = 5000;
        width = std::min(LaidText(m_typesetter, make(kLongest), kLongest).Enough(), kLongest) + 1;
    }
    constexpr float kLeast = 8;
    width = std::max(width, kLeast);
    const LaidText laid(m_typesetter, make(width), width);
    if (laid.Height() <= 0)
    {
        return;
    }
    const auto begin = [](Side side, float from, float to, float size) {
        return side == Side::Left ? from : side == Side::Right ? to - size : (from + to - size) / 2;
    };
    const float left = begin(place.across, frame.left, frame.right, width);
    const float top = begin(place.down, frame.top, frame.bottom, laid.Height());
    const Frame text = {left, top, left + width, top + laid.Height()};
    const D2D1::Matrix3x2F turn = Rotation(place.angle, MiddleOf(frame));
    // Its lines can be shorter.
    const float inside = (width - std::min(laid.Enough(), width)) / 2;
    const Frame letters = {text.left + inside, text.top, text.right - inside, text.bottom};
    const uint32_t paper = place.paper;
    Add(Around(letters, turn), [=](PrintedPage& page, float) {
        DrawTurned(page, turn, [&] {
            page.Fill(letters, paper);
            laid.Draw(page, text.left, text.top);
        });
    });
}

void Canvas::AddPicture(std::shared_ptr<const Picture> picture, const Frame& frame, float angle, float opacity)
{
    const D2D1::Matrix3x2F turn = Rotation(angle, MiddleOf(frame));
    Add(Around(frame, turn), [=, picture = std::move(picture)](PrintedPage& page, float) {
        DrawTurned(page, turn, [&] { page.DrawPicture(picture, frame, {0, 0, 1, 1}, opacity); });
    });
}

std::unique_ptr<PictureReader> Canvas::Finish(uint32_t paper)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, m_things.empty());
    Frame all = m_things[0].around;
    for (const Thing& thing : m_things)
    {
        all = {std::min(all.left, thing.around.left), std::min(all.top, thing.around.top),
               std::max(all.right, thing.around.right), std::max(all.bottom, thing.around.bottom)};
    }
    // Lines that are thinner than that would be too pale in a small picture.
    const float longer = std::max(all.Width(), all.Height());
    const float thinnest = std::max(0.5f, longer / 1000);
    const float margin = std::max(9.0f, 0.025f * longer);
    constexpr float kLargest = 14'400;
    const float scale = std::min(1.0f, kLargest / (longer + 2 * margin));
    auto page =
        std::make_unique<PrintedPage>((all.Width() + 2 * margin) * scale, (all.Height() + 2 * margin) * scale, paper);
    page->Turn(D2D1::Matrix3x2F::Translation(margin - all.left, margin - all.top) *
               D2D1::Matrix3x2F::Scale(scale, scale));
    std::ranges::for_each(m_things, [&](const Thing& thing) { thing.draw(*page, thinnest); });
    return page;
}

Point LeaveBox(const Frame& frame, std::string_view outline, Point outside) noexcept
{
    const Point middle = MiddleOf(frame);
    const float x = outside.x - middle.x;
    const float y = outside.y - middle.y;
    const float width = frame.Width() / 2;
    const float height = frame.Height() / 2;
    if ((x == 0 && y == 0) || width <= 0 || height <= 0)
    {
        return middle;
    }
    const float across = std::abs(x) / width;
    const float down = std::abs(y) / height;
    const float size = outline == "ellipse"   ? std::hypot(across, down)
                       : outline == "diamond" ? across + down
                                              : std::max(across, down);
    return {middle.x + x / size, middle.y + y / size};
}

std::vector<Block> MakeLines(std::wstring_view text, const Letters& letters, Side side)
{
    constexpr size_t kMost = 20'000;
    text = text.substr(0, kMost);
    std::vector<Block> blocks;
    while (!text.empty())
    {
        const std::wstring_view line = text.substr(0, text.find(L'\n'));
        text.remove_prefix(std::min(line.size() + 1, text.size()));
        Block block;
        block.paragraph = Paragraph{.end = letters, .side = side};
        if (!line.empty())
        {
            block.paragraph->pieces.push_back({.text = std::wstring(line), .letters = letters});
        }
        blocks.push_back(std::move(block));
    }
    return blocks;
}

} // namespace lc
