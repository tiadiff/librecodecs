#include "pch.h"

#include "office/outlines.h"

#include <charconv>
#include <cmath>
#include <numbers>

namespace lc
{
namespace
{

using namespace std::string_view_literals;

using Point = D2D1_POINT_2F;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kQuarter = kPi / 2;

void Append(Outline& outline, const Outline& other)
{
    outline.steps.insert(outline.steps.end(), other.steps.begin(), other.steps.end());
    outline.places.insert(outline.places.end(), other.places.begin(), other.places.end());
}

Outline MakeEllipse(const Frame& frame)
{
    Outline outline;
    AddArc(outline, {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2}, frame.Width() / 2,
           frame.Height() / 2, 0, 2 * kPi, true);
    outline.Close();
    return outline;
}

// The corners in the order top left, top right, bottom right, bottom left
Outline MakeRounded(const Frame& frame, const std::array<float, 4>& corners)
{
    const auto [left, top, right, bottom] = frame;
    const auto [first, second, third, fourth] = corners;
    Outline outline;
    AddArc(outline, {left + first, top + first}, first, first, kPi, kQuarter, true);
    AddArc(outline, {right - second, top + second}, second, second, -kQuarter, kQuarter, false);
    AddArc(outline, {right - third, bottom - third}, third, third, 0, kQuarter, false);
    AddArc(outline, {left + fourth, bottom - fourth}, fourth, fourth, kQuarter, kQuarter, false);
    outline.Close();
    return outline;
}

// Points in shares of the width and height
Outline MakePolygon(const Frame& frame, std::span<const Point> points)
{
    Outline outline;
    for (const auto& [x, y] : points)
    {
        outline.LineTo(frame.left + x * frame.Width(), frame.top + y * frame.Height());
    }
    outline.Close();
    return outline;
}

Outline MakePolygon(const Frame& frame, std::initializer_list<Point> points)
{
    return MakePolygon(frame, std::span(points.begin(), points.size()));
}

// Every second corner may be closer to the middle.
Outline MakeStar(const Frame& frame, int points, float inside)
{
    Outline outline;
    for (int i = 0; i < 2 * points; ++i)
    {
        const float angle = kPi * static_cast<float>(i) / static_cast<float>(points) - kQuarter;
        const float radius = i % 2 == 0 ? 0.5f : inside;
        outline.LineTo(frame.left + frame.Width() * (0.5f + radius * std::cos(angle)),
                       frame.top + frame.Height() * (0.5f + radius * std::sin(angle)));
    }
    outline.Close();
    return outline;
}

// What somebody says, as in a comic. The tip is so far away from the middle, in shares of the width and height.
Outline MakeBubble(std::string_view name, const Frame& frame, float x, float y)
{
    const float corner = std::min(frame.Width(), frame.Height()) * 0.16667f;
    Outline outline = name == "wedgeRectCallout"sv      ? Outline::Around(frame)
                      : name == "wedgeEllipseCallout"sv ? MakeEllipse(frame)
                                                        : MakeRounded(frame, {corner, corner, corner, corner});
    const Point middle = {(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
    const Point tip = {middle.x + x * frame.Width(), middle.y + y * frame.Height()};
    if (std::abs(x) <= 0.5f && std::abs(y) <= 0.5f)
    {
        return outline;
    }
    // It begins at the side that is closest to it.
    const bool isBeside = std::abs(x) > std::abs(y);
    const float half = (isBeside ? frame.Height() : frame.Width()) / 12;
    const float along = isBeside ? std::clamp(tip.y, frame.top + 2 * half + corner, frame.bottom - 2 * half - corner)
                                 : std::clamp(tip.x, frame.left + 2 * half + corner, frame.right - 2 * half - corner);
    const float edge =
        isBeside ? (x > 0 ? frame.right - 1 : frame.left + 1) : (y > 0 ? frame.bottom - 1 : frame.top + 1);
    const auto at = [&](float place) { return isBeside ? Point{edge, place} : Point{place, edge}; };
    outline.MoveTo(at(along - half).x, at(along - half).y);
    outline.LineTo(tip.x, tip.y);
    outline.LineTo(at(along + half).x, at(along + half).y);
    outline.Close();
    return outline;
}

// Those that are always the same, in shares of 21600
struct Polygon
{
    std::string_view name;
    std::vector<Point> points;
};

const std::vector<Polygon>& Polygons()
{
    static const std::vector<Polygon> polygons = {
        {"lightningBolt",
         {{8472, 0},
          {12860, 6080},
          {11050, 6797},
          {16577, 12007},
          {14767, 12877},
          {21600, 21600},
          {10012, 14915},
          {12222, 13987},
          {5022, 9705},
          {7602, 8382},
          {0, 3890}}},
        {"irregularSeal1",
         {{10800, 5800},  {14522, 0},     {14155, 5325},  {18380, 4457},  {16702, 7315},  {21097, 8137},
          {17607, 10475}, {21600, 13290}, {16837, 12942}, {18145, 18095}, {14020, 14457}, {13247, 19737},
          {10532, 14935}, {8485, 21600},  {7715, 15627},  {4762, 17617},  {5667, 13937},  {135, 14587},
          {3722, 11775},  {0, 8615},      {4627, 7617},   {370, 2295},    {7312, 6320},   {8352, 2295}}},
        {"irregularSeal2",
         {{11462, 4342},  {14790, 0},     {14525, 5777},  {18007, 3172},  {16380, 6532},  {21600, 6645},
          {16985, 9402},  {18270, 11290}, {16380, 12310}, {18877, 15632}, {14640, 14350}, {14942, 17370},
          {12180, 15935}, {11612, 18842}, {9872, 17370},  {8700, 19712},  {7527, 18125},  {4917, 21600},
          {4805, 18240},  {1285, 17825},  {3330, 15370},  {0, 12877},     {3935, 11592},  {1172, 8270},
          {5372, 7817},   {4502, 3625},   {8550, 6382},   {9722, 1887}}},
        {"flowChartMerge", {{0, 0}, {21600, 0}, {10800, 21600}}},
        {"rtTriangle", {{0, 0}, {21600, 21600}, {0, 21600}}},
        {"diamond", {{10800, 0}, {21600, 10800}, {10800, 21600}, {0, 10800}}},
        {"flowChartDecision", {{10800, 0}, {21600, 10800}, {10800, 21600}, {0, 10800}}},
        {"flowChartInputOutput", {{4320, 0}, {21600, 0}, {17280, 21600}, {0, 21600}}},
        {"flowChartManualInput", {{0, 4320}, {21600, 0}, {21600, 21600}, {0, 21600}}},
        {"flowChartManualOperation", {{0, 0}, {21600, 0}, {17280, 21600}, {4320, 21600}}},
        {"flowChartPunchedCard", {{0, 4320}, {4320, 0}, {21600, 0}, {21600, 21600}, {0, 21600}}},
        {"flowChartOffpageConnector", {{0, 0}, {21600, 0}, {21600, 17280}, {10800, 21600}, {0, 17280}}},
        {"flowChartCollate", {{0, 0}, {21600, 0}, {0, 21600}, {21600, 21600}}},
        {"pentagon", {{10800, 0}, {21600, 8250}, {17474, 21600}, {4126, 21600}, {0, 8250}}},
    };
    return polygons;
}

class OutlineMaker
{
public:
    OutlineMaker(std::string_view name, const Frame& frame, const std::map<std::string_view, float>& numbers)
        : m_name(name), m_numbers(numbers), m_frame(frame), m_width(std::max(frame.Width(), 0.01f)),
          m_height(std::max(frame.Height(), 0.01f)), m_shorter(std::min(m_width, m_height)),
          m_middle{(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2}
    {
    }

    Outline Make()
    {
        using Way = std::optional<Outline> (OutlineMaker::*)();
        for (const Way way : {&OutlineMaker::MakeLine, &OutlineMaker::MakeCorners, &OutlineMaker::MakeStraight,
                              &OutlineMaker::MakeArrow, &OutlineMaker::MakeRound, &OutlineMaker::MakeWithLines})
        {
            if (std::optional<Outline> outline = (this->*way)())
            {
                return std::move(*outline);
            }
        }
        const auto polygon = std::ranges::find(Polygons(), m_name, &Polygon::name);
        if (polygon == Polygons().end())
        {
            return Outline::Around(m_frame);
        }
        std::vector<Point> points = polygon->points;
        for (Point& point : points)
        {
            point = {point.x / 21'600, point.y / 21'600};
        }
        return MakePolygon(m_frame, points);
    }

    bool IsOpen() const noexcept { return m_isOpen; }

    // Where letters have space
    Frame TextFrame() const
    {
        // In shares of the width and height
        constexpr std::pair<std::string_view, Frame> kFrames[] = {
            {"ellipse", {0.1464f, 0.1464f, 0.8536f, 0.8536f}},
            {"flowChartConnector", {0.1464f, 0.1464f, 0.8536f, 0.8536f}},
            {"wedgeEllipseCallout", {0.1464f, 0.1464f, 0.8536f, 0.8536f}},
            {"donut", {0.1464f, 0.1464f, 0.8536f, 0.8536f}},
            {"smileyFace", {0.1464f, 0.1464f, 0.8536f, 0.8536f}},
            {"diamond", {0.25f, 0.25f, 0.75f, 0.75f}},
            {"flowChartDecision", {0.25f, 0.25f, 0.75f, 0.75f}},
            {"triangle", {0.25f, 0.5f, 0.75f, 1}},
            {"flowChartExtract", {0.25f, 0.5f, 0.75f, 1}},
            {"flowChartMerge", {0.25f, 0, 0.75f, 0.5f}},
            {"rtTriangle", {0.0833f, 0.5833f, 0.5833f, 0.9167f}},
            {"parallelogram", {0.2f, 0.1f, 0.8f, 0.9f}},
            {"flowChartInputOutput", {0.2f, 0, 0.8f, 1}},
            {"flowChartPreparation", {0.2f, 0, 0.8f, 1}},
            {"flowChartManualOperation", {0.2f, 0, 0.8f, 1}},
            {"flowChartManualInput", {0, 0.2f, 1, 1}},
            {"flowChartPunchedCard", {0, 0.2f, 1, 1}},
            {"flowChartOffpageConnector", {0, 0, 1, 0.8f}},
            {"flowChartDocument", {0, 0, 1, 0.8f}},
            {"flowChartMultidocument", {0, 0, 1, 0.8f}},
            {"flowChartPunchedTape", {0, 0.2f, 1, 0.8f}},
            {"flowChartTerminator", {0.05f, 0.1464f, 0.95f, 0.8536f}},
            {"flowChartMagneticDisk", {0, 0.3333f, 1, 0.8333f}},
            {"flowChartPredefinedProcess", {0.125f, 0, 0.875f, 1}},
            {"flowChartInternalStorage", {0.125f, 0.125f, 1, 1}},
            {"cloud", {0.069f, 0.0755f, 0.791f, 0.8026f}},
            {"cloudCallout", {0.069f, 0.0755f, 0.791f, 0.8026f}},
            {"heart", {0.1667f, 0.25f, 0.8333f, 0.6667f}},
            {"star5", {0.309f, 0.382f, 0.691f, 0.764f}},
            {"star8", {0.2f, 0.2f, 0.8f, 0.8f}},
            {"star16", {0.2f, 0.2f, 0.8f, 0.8f}},
            {"star24", {0.2f, 0.2f, 0.8f, 0.8f}},
            {"star32", {0.2f, 0.2f, 0.8f, 0.8f}},
            {"irregularSeal1", {0.2142f, 0.2919f, 0.7834f, 0.6432f}},
            {"irregularSeal2", {0.2486f, 0.295f, 0.6815f, 0.6844f}},
            {"wave", {0, 0.25f, 1, 0.75f}},
        };
        const auto known = std::ranges::find(kFrames, m_name, &std::pair<std::string_view, Frame>::first);
        Frame inside = known != std::end(kFrames) ? known->second : Frame{0, 0, 1, 1};
        const float x = m_shorter / m_width;
        const float y = m_shorter / m_height;
        if (Is("roundRect"sv) || Is("flowChartAlternateProcess"sv) || Is("wedgeRoundRectCallout"sv))
        {
            const float corner = 0.29289f * (Is("roundRect"sv) ? Number("adj"sv, 0.16667f, 0, 0.5f) : 0.16667f);
            inside = {corner * x, corner * y, 1 - corner * x, 1 - corner * y};
        }
        else if (Is("homePlate"sv) || Is("chevron"sv))
        {
            const float tip = std::clamp(Number("adj"sv, 0.5f) * x, 0.0f, 0.9f);
            inside = Is("chevron"sv) ? Frame{std::min(tip, 0.45f), 0, 1 - std::min(tip, 0.45f), 1}
                                     : Frame{0, 0, 1 - tip / 2, 1};
        }
        else if (Is("rightArrow"sv) || Is("leftArrow"sv) || Is("leftRightArrow"sv) || Is("notchedRightArrow"sv))
        {
            const float edge = (1 - Number("adj1"sv, 0.5f, 0, 1)) / 2;
            inside = {0, edge, 1, 1 - edge};
        }
        else if (Is("upArrow"sv) || Is("downArrow"sv) || Is("upDownArrow"sv))
        {
            const float edge = (1 - Number("adj1"sv, 0.5f, 0, 1)) / 2;
            inside = {edge, 0, 1 - edge, 1};
        }
        else if (m_name.ends_with("ArrowCallout"sv))
        {
            const float share = 1 - Number("adj4"sv, 0.64977f, 0, 1);
            inside = Is("rightArrowCallout"sv)  ? Frame{0, 0, 1 - share, 1}
                     : Is("leftArrowCallout"sv) ? Frame{share, 0, 1, 1}
                     : Is("downArrowCallout"sv) ? Frame{0, 0, 1, 1 - share}
                     : Is("upArrowCallout"sv)   ? Frame{0, share, 1, 1}
                                                : inside;
        }
        else if (Is("can"sv))
        {
            const float lid = std::min(Number("adj"sv, 0.25f, 0, 1) * y, 0.5f);
            inside = {0, lid, 1, 1 - lid / 2};
        }
        else if (Is("cube"sv))
        {
            const float depth = Number("adj"sv, 0.25f, 0, 1);
            inside = {0, depth * y, 1 - depth * x, 1};
        }
        else if (Is("frame"sv) || Is("bevel"sv))
        {
            const float edge = Number(Is("frame"sv) ? "adj1"sv : "adj"sv, 0.125f, 0, 0.4f);
            inside = {edge * x, edge * y, 1 - edge * x, 1 - edge * y};
        }
        else if (Is("foldedCorner"sv))
        {
            inside.bottom = 1 - Number("adj"sv, 0.16667f, 0, 0.5f) * y;
        }
        return {m_frame.left + inside.left * m_width, m_frame.top + inside.top * m_height,
                m_frame.left + inside.right * m_width, m_frame.top + inside.bottom * m_height};
    }

private:
    bool Is(std::string_view name) const noexcept { return m_name == name; }

    // One of the numbers that change it. Most of them are shares of the shorter side.
    float Number(std::string_view key, float usual) const
    {
        const auto found = m_numbers.find(key);
        return found != m_numbers.end() && std::isfinite(found->second) ? found->second : usual;
    }
    float Number(std::string_view key, float usual, float least, float most) const
    {
        return std::clamp(Number(key, usual), least, most);
    }
    // The same as an angle. They are written in 60000ths of a degree, but here as if they were shares.
    float Angle(std::string_view key, float degrees) const
    {
        const auto found = m_numbers.find(key);
        const float given = found != m_numbers.end() ? found->second * 100'000 / 60'000 : degrees;
        return std::isfinite(given) ? ToCircle(std::fmod(given, 360.0f) * kPi / 180, m_width, m_height) : 0.0f;
    }
    static float Between(float begin, float end) noexcept { return end > begin ? end - begin : end - begin + 2 * kPi; }

    void Move(Outline& outline, float x, float y) const
    {
        outline.MoveTo(m_frame.left + x * m_width, m_frame.top + y * m_height);
    }
    void Line(Outline& outline, float x, float y) const
    {
        outline.LineTo(m_frame.left + x * m_width, m_frame.top + y * m_height);
    }
    // Something that is only drawn and does not change what is filled
    void Trace(Outline& outline, std::initializer_list<Point> points) const
    {
        const auto toPlace = [&](Point point) {
            return Point{m_frame.left + point.x * m_width, m_frame.top + point.y * m_height};
        };
        const Point first = toPlace(*points.begin());
        outline.TraceFrom(first.x, first.y);
        for (const Point& point : std::span(points.begin(), points.size()).subspan(1))
        {
            outline.LineTo(toPlace(point).x, toPlace(point).y);
        }
    }

    // --- Lines ------------------------------------------------------------------------------------------------------

    std::optional<Outline> MakeLine()
    {
        const auto [left, top, right, bottom] = m_frame;
        Outline outline;
        m_isOpen = true;
        if (Is("line"sv) || Is("lineInv"sv) || m_name.starts_with("straightConnector"sv))
        {
            outline.MoveTo(left, Is("lineInv"sv) ? bottom : top);
            outline.LineTo(right, Is("lineInv"sv) ? top : bottom);
            return outline;
        }
        if (m_name.starts_with("bentConnector"sv) || m_name.starts_with("curvedConnector"sv))
        {
            const float middle = left + m_width * Number("adj1"sv, 0.5f);
            outline.MoveTo(left, top);
            if (m_name.starts_with("curved"sv))
            {
                outline.CurveTo({middle, top}, {middle, bottom}, {right, bottom});
                return outline;
            }
            const bool isSimple = Is("bentConnector2"sv);
            outline.LineTo(isSimple ? right : middle, top);
            if (!isSimple)
            {
                outline.LineTo(middle, bottom);
            }
            outline.LineTo(right, bottom);
            return outline;
        }
        if (Is("arc"sv))
        {
            const float begin = Angle("adj1"sv, 270);
            AddArc(outline, m_middle, m_width / 2, m_height / 2, begin, Between(begin, Angle("adj2"sv, 0)), true);
            return outline;
        }
        const bool isPair = Is("bracketPair"sv) || Is("bracePair"sv);
        const bool isBrace = Is("leftBrace"sv) || Is("rightBrace"sv) || Is("bracePair"sv);
        const bool isLeft = Is("leftBrace"sv) || Is("leftBracket"sv);
        if (isPair || isBrace || isLeft || Is("rightBracket"sv))
        {
            const float corner = m_shorter * Number(isPair    ? "adj"sv
                                                    : isBrace ? "adj1"sv
                                                              : "adj"sv,
                                                    Is("bracketPair"sv) ? 0.16667f : 0.08333f, 0, 0.5f);
            const float place = isPair ? 0.5f : Number("adj2"sv, 0.5f, 0, 1);
            const float wide = isPair ? corner : isBrace ? m_width / 2 : m_width;
            if (isPair || isLeft)
            {
                AddBracket(outline, left, 1, wide, corner, isBrace ? std::optional(place) : std::nullopt);
            }
            if (isPair || !isLeft)
            {
                AddBracket(outline, right, -1, wide, corner, isBrace ? std::optional(place) : std::nullopt);
            }
            return outline;
        }
        m_isOpen = false;
        return std::nullopt;
    }

    // From its upper to its lower end. It opens in this direction, and a brace has a tip at this place.
    void AddBracket(Outline& outline, float outside, float direction, float wide, float corner,
                    std::optional<float> tip) const
    {
        const auto [left, top, right, bottom] = m_frame;
        const float end = tip ? outside + 2 * direction * wide : outside + direction * wide;
        const float stem = end - direction * wide;
        const float high = std::min(corner, m_height / 4);
        constexpr float kPull = 0.5523f; // makes a curve round
        const auto curve = [&](Point from, Point to, bool isAcrossFirst) {
            const Point first = isAcrossFirst ? Point{from.x + (to.x - from.x) * kPull, from.y}
                                              : Point{from.x, from.y + (to.y - from.y) * kPull};
            const Point second = isAcrossFirst ? Point{to.x, to.y - (to.y - from.y) * kPull}
                                               : Point{to.x - (to.x - from.x) * kPull, to.y};
            outline.CurveTo(first, second, to);
        };
        outline.MoveTo(end, top);
        curve({end, top}, {stem, top + high}, true);
        if (tip)
        {
            const float middle = std::clamp(top + *tip * m_height, top + 2 * high, bottom - 2 * high);
            outline.LineTo(stem, middle - high);
            curve({stem, middle - high}, {outside, middle}, false);
            curve({outside, middle}, {stem, middle + high}, true);
        }
        outline.LineTo(stem, bottom - high);
        curve({stem, bottom - high}, {end, bottom}, false);
    }

    // --- Rectangles whose corners are different ---------------------------------------------------------------------

    std::optional<Outline> MakeCorners()
    {
        const auto cornerOf = [&](std::string_view key, float usual) {
            return m_shorter * Number(key, usual, 0, 0.5f);
        };
        if (Is("roundRect"sv) || Is("flowChartAlternateProcess"sv))
        {
            const float corner = Is("roundRect"sv) ? cornerOf("adj"sv, 0.16667f) : m_shorter / 6;
            return MakeRounded(m_frame, {corner, corner, corner, corner});
        }
        if (Is("flowChartTerminator"sv))
        {
            return MakeRounded(m_frame, {m_shorter / 2, m_shorter / 2, m_shorter / 2, m_shorter / 2});
        }
        if (Is("flowChartDelay"sv))
        {
            return MakeRounded(m_frame, {0, m_shorter / 2, m_shorter / 2, 0});
        }
        if (Is("round1Rect"sv))
        {
            return MakeRounded(m_frame, {0, cornerOf("adj"sv, 0.16667f), 0, 0});
        }
        if (Is("round2SameRect"sv))
        {
            const float above = cornerOf("adj1"sv, 0.16667f);
            const float below = cornerOf("adj2"sv, 0);
            return MakeRounded(m_frame, {above, above, below, below});
        }
        if (Is("round2DiagRect"sv))
        {
            const float one = cornerOf("adj1"sv, 0.16667f);
            const float other = cornerOf("adj2"sv, 0);
            return MakeRounded(m_frame, {one, other, one, other});
        }
        if (Is("snip1Rect"sv))
        {
            return MakeCut({0, cornerOf("adj"sv, 0.16667f), 0, 0});
        }
        if (Is("snip2SameRect"sv))
        {
            const float above = cornerOf("adj1"sv, 0.16667f);
            const float below = cornerOf("adj2"sv, 0);
            return MakeCut({above, above, below, below});
        }
        if (Is("snip2DiagRect"sv))
        {
            const float one = cornerOf("adj1"sv, 0);
            const float other = cornerOf("adj2"sv, 0.16667f);
            return MakeCut({one, other, one, other});
        }
        if (Is("plaque"sv))
        {
            const auto [left, top, right, bottom] = m_frame;
            const float corner = cornerOf("adj"sv, 0.16667f);
            Outline outline;
            AddArc(outline, {left, top}, corner, corner, kQuarter, -kQuarter, true);
            AddArc(outline, {right, top}, corner, corner, kPi, -kQuarter, false);
            AddArc(outline, {right, bottom}, corner, corner, -kQuarter, -kQuarter, false);
            AddArc(outline, {left, bottom}, corner, corner, 0, -kQuarter, false);
            outline.Close();
            return outline;
        }
        return std::nullopt;
    }

    Outline MakeCut(const std::array<float, 4>& corners) const
    {
        const auto [first, second, third, fourth] = corners;
        const auto x = [&](float length) { return length / m_width; };
        const auto y = [&](float length) { return length / m_height; };
        return MakePolygon(m_frame, {{x(first), 0},
                                     {1 - x(second), 0},
                                     {1, y(second)},
                                     {1, 1 - y(third)},
                                     {1 - x(third), 1},
                                     {x(fourth), 1},
                                     {0, 1 - y(fourth)},
                                     {0, y(first)}});
    }

    // --- Other shapes with straight sides ---------------------------------------------------------------------------

    std::optional<Outline> MakeStraight()
    {
        // The usual number, as a share of the width and of the height
        const auto across = [&](std::string_view key, float usual, float most) {
            return std::clamp(Number(key, usual) * m_shorter / m_width, 0.0f, most);
        };
        const auto down = [&](std::string_view key, float usual, float most) {
            return std::clamp(Number(key, usual) * m_shorter / m_height, 0.0f, most);
        };
        if (Is("triangle"sv) || Is("flowChartExtract"sv))
        {
            return MakePolygon(m_frame, {{Number("adj"sv, 0.5f), 0}, {1, 1}, {0, 1}});
        }
        if (Is("parallelogram"sv))
        {
            const float lean = across("adj"sv, 0.25f, 1);
            return MakePolygon(m_frame, {{lean, 0}, {1, 0}, {1 - lean, 1}, {0, 1}});
        }
        if (Is("trapezoid"sv))
        {
            const float lean = across("adj"sv, 0.25f, 0.5f);
            return MakePolygon(m_frame, {{lean, 0}, {1 - lean, 0}, {1, 1}, {0, 1}});
        }
        if (Is("nonIsoscelesTrapezoid"sv))
        {
            return MakePolygon(
                m_frame, {{across("adj1"sv, 0.25f, 0.5f), 0}, {1 - across("adj2"sv, 0.25f, 0.5f), 0}, {1, 1}, {0, 1}});
        }
        if (Is("hexagon"sv) || Is("flowChartPreparation"sv))
        {
            const float lean = Is("hexagon"sv) ? across("adj"sv, 0.25f, 0.5f) : 0.2f;
            return MakePolygon(m_frame, {{lean, 0}, {1 - lean, 0}, {1, 0.5f}, {1 - lean, 1}, {lean, 1}, {0, 0.5f}});
        }
        if (Is("octagon"sv))
        {
            const float x = across("adj"sv, 0.29289f, 0.5f);
            const float y = down("adj"sv, 0.29289f, 0.5f);
            return MakePolygon(m_frame,
                               {{x, 0}, {1 - x, 0}, {1, y}, {1, 1 - y}, {1 - x, 1}, {x, 1}, {0, 1 - y}, {0, y}});
        }
        if (Is("heptagon"sv) || Is("decagon"sv) || Is("dodecagon"sv))
        {
            const int corners = Is("heptagon"sv) ? 7 : Is("decagon"sv) ? 10 : 12;
            return MakeStar(m_frame, corners, 0.5f * std::cos(kPi / static_cast<float>(corners)));
        }
        if (Is("homePlate"sv) || Is("chevron"sv))
        {
            const float tip = across("adj"sv, 0.5f, 1);
            return Is("chevron"sv)
                       ? MakePolygon(m_frame, {{0, 0}, {1 - tip, 0}, {1, 0.5f}, {1 - tip, 1}, {0, 1}, {tip, 0.5f}})
                       : MakePolygon(m_frame, {{0, 0}, {1 - tip, 0}, {1, 0.5f}, {1 - tip, 1}, {0, 1}});
        }
        if (m_name.starts_with("star"sv))
        {
            int points = 5;
            std::from_chars(m_name.data() + 4, m_name.data() + m_name.size(), points);
            constexpr std::pair<int, float> kUsual[] = {
                {4, 0.125f}, {5, 0.19098f}, {6, 0.28868f}, {7, 0.34601f}, {10, 0.42533f}};
            const auto usual = std::ranges::find(kUsual, points, &std::pair<int, float>::first);
            const float inside = Number("adj"sv, usual != std::end(kUsual) ? usual->second : 0.375f, 0, 0.5f);
            return MakeStar(m_frame, std::clamp(points, 3, 64), inside);
        }
        if (Is("plus"sv) || Is("mathPlus"sv))
        {
            const float x = Is("plus"sv) ? across("adj"sv, 0.25f, 0.5f) : 0.38f;
            const float y = Is("plus"sv) ? down("adj"sv, 0.25f, 0.5f) : 0.38f;
            return MakePolygon(m_frame, {{x, 0},
                                         {1 - x, 0},
                                         {1 - x, y},
                                         {1, y},
                                         {1, 1 - y},
                                         {1 - x, 1 - y},
                                         {1 - x, 1},
                                         {x, 1},
                                         {x, 1 - y},
                                         {0, 1 - y},
                                         {0, y},
                                         {x, y}});
        }
        if (Is("mathMinus"sv) || Is("mathEqual"sv))
        {
            const float half = Number("adj1"sv, 0.23520f, 0, 1) / 2;
            const float away = Is("mathEqual"sv) ? half + Number("adj2"sv, 0.11760f, 0, 0.5f) / 2 : 0;
            Outline outline = MakePolygon(m_frame, {{0.13f, 0.5f - away - half},
                                                    {0.87f, 0.5f - away - half},
                                                    {0.87f, 0.5f - away + half},
                                                    {0.13f, 0.5f - away + half}});
            if (away > 0)
            {
                Append(outline, MakePolygon(m_frame, {{0.13f, 0.5f + away - half},
                                                      {0.87f, 0.5f + away - half},
                                                      {0.87f, 0.5f + away + half},
                                                      {0.13f, 0.5f + away + half}}));
            }
            return outline;
        }
        if (Is("mathMultiply"sv))
        {
            constexpr float kArm = 0.11f;
            constexpr float kEnd = 0.2f;
            return MakePolygon(m_frame, {{kEnd, kEnd + kArm},
                                         {kEnd + kArm, kEnd},
                                         {0.5f, 0.5f - kArm},
                                         {1 - kEnd - kArm, kEnd},
                                         {1 - kEnd, kEnd + kArm},
                                         {0.5f + kArm, 0.5f},
                                         {1 - kEnd, 1 - kEnd - kArm},
                                         {1 - kEnd - kArm, 1 - kEnd},
                                         {0.5f, 0.5f + kArm},
                                         {kEnd + kArm, 1 - kEnd},
                                         {kEnd, 1 - kEnd - kArm},
                                         {0.5f - kArm, 0.5f}});
        }
        if (Is("corner"sv))
        {
            const float x = across("adj2"sv, 0.5f, 1);
            const float y = 1 - down("adj1"sv, 0.5f, 1);
            return MakePolygon(m_frame, {{0, 0}, {x, 0}, {x, y}, {1, y}, {1, 1}, {0, 1}});
        }
        if (Is("halfFrame"sv))
        {
            const float x = across("adj2"sv, 0.33333f, 1);
            const float y = down("adj1"sv, 0.33333f, 1);
            return MakePolygon(m_frame, {{0, 0}, {1, 0}, {1 - y, y}, {x, y}, {x, 1 - x}, {0, 1}});
        }
        if (Is("diagStripe"sv))
        {
            const float share = Number("adj"sv, 0.5f, 0, 1);
            return MakePolygon(m_frame, {{0, share}, {share, 0}, {1, 0}, {0, 1}});
        }
        if (Is("frame"sv) || Is("bevel"sv))
        {
            const std::string_view key = Is("frame"sv) ? "adj1"sv : "adj"sv;
            const float x = across(key, 0.125f, 0.5f);
            const float y = down(key, 0.125f, 0.5f);
            Outline outline = Outline::Around(m_frame);
            if (Is("frame"sv))
            {
                Append(outline, MakePolygon(m_frame, {{x, y}, {x, 1 - y}, {1 - x, 1 - y}, {1 - x, y}}));
                return outline;
            }
            Trace(outline, {{0, 0}, {x, y}, {1 - x, y}, {1, 0}});
            Trace(outline, {{x, y}, {x, 1 - y}, {1 - x, 1 - y}, {1 - x, y}});
            Trace(outline, {{x, 1 - y}, {0, 1}});
            Trace(outline, {{1 - x, 1 - y}, {1, 1}});
            return outline;
        }
        return std::nullopt;
    }

    // --- Arrows -----------------------------------------------------------------------------------------------------

    // An arrow that goes to the right in a frame of this size. Everything is a share of its width and height.
    static std::vector<Point> MakeArrowPoints(float shaft, float tip, float notch)
    {
        const float above = (1 - shaft) / 2;
        std::vector<Point> points = {{0, above},   {1 - tip, above},     {1 - tip, 0},  {1, 0.5f},
                                     {1 - tip, 1}, {1 - tip, 1 - above}, {0, 1 - above}};
        if (notch > 0)
        {
            points.push_back({notch, 0.5f});
        }
        return points;
    }

    // The same with one of the sides on which an arrow goes out, in the order left, top, right and bottom
    std::optional<Outline> MakeArrow()
    {
        constexpr std::pair<std::string_view, int> kSimple[] = {
            {"leftArrow", 0},         {"upArrow", 1},           {"rightArrow", 2},       {"downArrow", 3},
            {"curvedLeftArrow", 0},   {"curvedUpArrow", 1},     {"curvedRightArrow", 2}, {"curvedDownArrow", 3},
            {"notchedRightArrow", 2}, {"stripedRightArrow", 2},
        };
        const auto simple = std::ranges::find(kSimple, m_name, &std::pair<std::string_view, int>::first);
        if (simple != std::end(kSimple))
        {
            const bool isCurved = m_name.starts_with("curved"sv);
            const int side = simple->second;
            const float length = side % 2 == 0 ? m_width : m_height;
            const float shaft = isCurved ? 0.5f : Number("adj1"sv, 0.5f, 0, 1);
            const float tip = std::min((isCurved ? 0.5f : Number("adj2"sv, 0.5f, 0, 100)) * m_shorter / length, 1.0f);
            const float notch = Is("notchedRightArrow"sv) ? shaft * tip : 0;
            std::vector<Point> points = MakeArrowPoints(shaft, tip, notch);
            for (Point& point : points)
            {
                const float along = side < 2 ? 1 - point.x : point.x;
                point = side % 2 == 0 ? Point{along, point.y} : Point{point.y, along};
            }
            return MakePolygon(m_frame, points);
        }
        if (Is("bentUpArrow"sv))
        {
            const float head = m_shorter * Number("adj2"sv, 0.25f, 0, 0.5f) / m_width;
            const float half = m_shorter * Number("adj1"sv, 0.25f, 0, 1) / 2 / m_width;
            const float tip = m_shorter * Number("adj3"sv, 0.25f, 0, 0.5f) / m_height;
            const float floor = 1 - m_shorter * Number("adj1"sv, 0.25f, 0, 1) / m_height;
            const float middle = 1 - head;
            return MakePolygon(m_frame, {{0, floor},
                                         {middle - half, floor},
                                         {middle - half, tip},
                                         {1 - 2 * head, tip},
                                         {middle, 0},
                                         {1, tip},
                                         {middle + half, tip},
                                         {middle + half, 1},
                                         {0, 1}});
        }
        if (Is("leftUpArrow"sv) || Is("leftRightUpArrow"sv))
        {
            const float head = m_shorter * Number("adj2"sv, 0.25f, 0, 0.5f);
            const float half = m_shorter * Number("adj1"sv, 0.25f, 0, 1) / 2;
            const float tip = m_shorter * Number("adj3"sv, 0.25f, 0, 0.5f);
            const auto x = [&](float length) { return length / m_width; };
            const auto y = [&](float length) { return length / m_height; };
            const bool isBoth = Is("leftRightUpArrow"sv);
            const float across = isBoth ? 0.5f : 1 - x(head); // where the one that goes up is
            const float down = 1 - y(head);
            std::vector<Point> points = {{0, down},
                                         {x(tip), down - y(head)},
                                         {x(tip), down - y(half)},
                                         {across - x(half), down - y(half)},
                                         {across - x(half), y(tip)},
                                         {across - x(head), y(tip)},
                                         {across, 0},
                                         {across + x(head), y(tip)},
                                         {across + x(half), y(tip)}};
            const std::vector<Point> end = isBoth ? std::vector<Point>{{across + x(half), down - y(half)},
                                                                       {1 - x(tip), down - y(half)},
                                                                       {1 - x(tip), down - y(head)},
                                                                       {1, down},
                                                                       {1 - x(tip), 1},
                                                                       {1 - x(tip), down + y(half)}}
                                                  : std::vector<Point>{{across + x(half), down + y(half)}};
            points.insert(points.end(), end.begin(), end.end());
            points.insert(points.end(), {{x(tip), down + y(half)}, {x(tip), 1}});
            return MakePolygon(m_frame, points);
        }
        if (Is("bentArrow"sv))
        {
            return MakeBentArrow();
        }
        if (Is("uturnArrow"sv))
        {
            return MakeTurningArrow();
        }
        return MakeArrows();
    }

    // It goes up and then to the right.
    Outline MakeBentArrow() const
    {
        const auto [left, top, right, bottom] = m_frame;
        const float shaft = m_shorter * Number("adj1"sv, 0.25f, 0, 0.5f);
        const float head = std::max(m_shorter * Number("adj2"sv, 0.25f, 0, 0.5f), shaft / 2);
        const float tip = m_shorter * Number("adj3"sv, 0.25f, 0, 0.5f);
        const float above = head - shaft / 2;
        const float bend =
            std::clamp(m_shorter * Number("adj4"sv, 0.4375f, 0, 1), 0.0f, std::min(m_width - tip, m_height - above));
        const float inside = std::max(bend - shaft, 0.0f);
        Outline outline;
        outline.MoveTo(left, bottom);
        AddArc(outline, {left + bend, top + above + bend}, bend, bend, kPi, kQuarter, false);
        outline.LineTo(right - tip, top + above);
        outline.LineTo(right - tip, top);
        outline.LineTo(right, top + head);
        outline.LineTo(right - tip, top + 2 * head);
        outline.LineTo(right - tip, top + above + shaft);
        AddArc(outline, {left + shaft + inside, top + above + shaft + inside}, inside, inside, -kQuarter, -kQuarter,
               false);
        outline.LineTo(left + shaft, bottom);
        outline.Close();
        return outline;
    }

    // It goes up, to the right, and down again.
    Outline MakeTurningArrow() const
    {
        const auto [left, top, right, bottom] = m_frame;
        const float shaft = m_shorter * Number("adj1"sv, 0.25f, 0, 0.5f);
        const float head = std::max(m_shorter * Number("adj2"sv, 0.25f, 0, 0.25f), shaft / 2);
        const float end = top + m_height * Number("adj5"sv, 0.75f, 0.2f, 1);
        const float neck = std::max(end - m_shorter * Number("adj3"sv, 0.25f, 0, 0.5f), top + shaft);
        const float middle = right - head;
        const float outside = middle + shaft / 2;
        const float bend =
            std::clamp(m_shorter * Number("adj4"sv, 0.4375f, 0, 1), 0.0f, std::min((outside - left) / 2, neck - top));
        const float inside = std::max(bend - shaft, 0.0f);
        Outline outline;
        outline.MoveTo(left, bottom);
        AddArc(outline, {left + bend, top + bend}, bend, bend, kPi, kQuarter, false);
        AddArc(outline, {outside - bend, top + bend}, bend, bend, -kQuarter, kQuarter, false);
        outline.LineTo(outside, neck);
        outline.LineTo(right, neck);
        outline.LineTo(middle, end);
        outline.LineTo(middle - head, neck);
        outline.LineTo(outside - shaft, neck);
        AddArc(outline, {outside - shaft - inside, top + shaft + inside}, inside, inside, 0, -kQuarter, false);
        AddArc(outline, {left + shaft + inside, top + shaft + inside}, inside, inside, -kQuarter, -kQuarter, false);
        outline.LineTo(left + shaft, bottom);
        outline.Close();
        return outline;
    }

    // A box with an arrow on some of its sides. Without a box, they meet in the middle.
    std::optional<Outline> MakeArrows() const
    {
        struct Kind
        {
            std::string_view name;
            std::array<bool, 4> sides; // left, top, right and bottom
            float usual;               // how thick the arrows are, and how long
            float box;                 // which share of the frame it has
        };
        constexpr Kind kKinds[] = {
            {"leftArrowCallout", {true, false, false, false}, 0.25f, 0.64977f},
            {"upArrowCallout", {false, true, false, false}, 0.25f, 0.64977f},
            {"rightArrowCallout", {false, false, true, false}, 0.25f, 0.64977f},
            {"downArrowCallout", {false, false, false, true}, 0.25f, 0.64977f},
            {"leftRightArrowCallout", {true, false, true, false}, 0.25f, 0.48123f},
            {"upDownArrowCallout", {false, true, false, true}, 0.25f, 0.48123f},
            {"quadArrowCallout", {true, true, true, true}, 0.18515f, 0.48123f},
            {"quadArrow", {true, true, true, true}, 0.225f, 0},
            {"leftRightArrow", {true, false, true, false}, 0.5f, 0},
            {"upDownArrow", {false, true, false, true}, 0.5f, 0},
        };
        const auto kind = std::ranges::find(kKinds, m_name, &Kind::name);
        if (kind == std::end(kKinds))
        {
            return std::nullopt;
        }
        const auto [left, top, right, bottom] = m_frame;
        const bool isAcross = kind->sides[0] || kind->sides[2];
        const bool isDown = kind->sides[1] || kind->sides[3];
        const bool isSimple = kind->box == 0 && !(isAcross && isDown);
        // Those that are only an arrow are as thick as the frame allows.
        const float thick = isSimple ? (isAcross ? m_height : m_width) : m_shorter;
        const float shaft = thick * Number("adj1"sv, kind->usual, 0, 1) / 2;
        const float head = isSimple ? thick / 2 : thick * Number("adj2"sv, kind->usual, 0, 0.5f);
        const float tip = std::min(m_shorter * Number(isSimple ? "adj2"sv : "adj3"sv, kind->usual, 0, 100),
                                   (isAcross ? m_width : m_height) / 2);
        const float share = kind->box > 0 ? Number("adj4"sv, kind->box, 0, 1) : 0;
        Frame box = m_frame;
        const auto shrink = [&](float& from, float& to, bool isFirst, bool isLast, float middle) {
            const float length = kind->box > 0 ? (to - from) * share : isSimple ? 0 : 2 * shaft;
            if (isFirst && isLast)
            {
                from = middle - length / 2;
                to = middle + length / 2;
            }
            else
            {
                (isFirst ? from : to) = isFirst ? to - length : from + length;
            }
        };
        if (isAcross)
        {
            shrink(box.left, box.right, kind->sides[0], kind->sides[2], m_middle.x);
        }
        if (isDown)
        {
            shrink(box.top, box.bottom, kind->sides[1], kind->sides[3], m_middle.y);
        }
        if (isSimple)
        {
            (isAcross ? box.top : box.left) = (isAcross ? m_middle.y : m_middle.x) - shaft;
            (isAcross ? box.bottom : box.right) = (isAcross ? m_middle.y : m_middle.x) + shaft;
        }
        // Around it, beginning at the corner below and left
        Outline outline;
        const auto go = [&](bool isArrow, Point from, Point to, Point outside, Point end) {
            // Along this side, and in the direction of the arrow
            const Point along = {to.x > from.x   ? 1.0f
                                 : to.x < from.x ? -1.0f
                                                 : 0.0f,
                                 to.y > from.y   ? 1.0f
                                 : to.y < from.y ? -1.0f
                                                 : 0.0f};
            outline.LineTo(from.x, from.y);
            if (!isArrow)
            {
                return;
            }
            const Point neck = {end.x - outside.x * tip, end.y - outside.y * tip};
            const Point root = {outside.x != 0 ? from.x : end.x, outside.y != 0 ? from.y : end.y};
            outline.LineTo(root.x - along.x * shaft, root.y - along.y * shaft);
            outline.LineTo(neck.x - along.x * shaft, neck.y - along.y * shaft);
            outline.LineTo(neck.x - along.x * head, neck.y - along.y * head);
            outline.LineTo(end.x, end.y);
            outline.LineTo(neck.x + along.x * head, neck.y + along.y * head);
            outline.LineTo(neck.x + along.x * shaft, neck.y + along.y * shaft);
            outline.LineTo(root.x + along.x * shaft, root.y + along.y * shaft);
        };
        go(kind->sides[0], {box.left, box.bottom}, {box.left, box.top}, {-1, 0}, {left, m_middle.y});
        go(kind->sides[1], {box.left, box.top}, {box.right, box.top}, {0, -1}, {m_middle.x, top});
        go(kind->sides[2], {box.right, box.top}, {box.right, box.bottom}, {1, 0}, {right, m_middle.y});
        go(kind->sides[3], {box.right, box.bottom}, {box.left, box.bottom}, {0, 1}, {m_middle.x, bottom});
        outline.Close();
        return outline;
    }

    // --- Round ones -------------------------------------------------------------------------------------------------

    std::optional<Outline> MakeRound()
    {
        const auto [left, top, right, bottom] = m_frame;
        const float half = m_width / 2;
        const float high = m_height / 2;
        Outline outline;
        if (Is("ellipse"sv) || Is("flowChartConnector"sv))
        {
            return MakeEllipse(m_frame);
        }
        if (Is("wedgeRoundRectCallout"sv) || Is("wedgeRectCallout"sv) || Is("wedgeEllipseCallout"sv))
        {
            return MakeBubble(m_name, m_frame, Number("adj1"sv, -0.20833f), Number("adj2"sv, 0.625f));
        }
        if (Is("donut"sv))
        {
            const float ring = m_shorter * Number("adj"sv, 0.25f, 0, 0.5f);
            outline = MakeEllipse(m_frame);
            Append(outline, MakeEllipse({left + ring, top + ring, right - ring, bottom - ring}));
            return outline;
        }
        if (Is("noSmoking"sv))
        {
            const float ring = m_shorter * Number("adj"sv, 0.1875f, 0, 0.5f);
            const float inside = std::max(m_shorter / 2 - ring, 0.01f);
            const float free = std::asin(std::min(ring / 2 / inside, 1.0f));
            outline = MakeEllipse(m_frame);
            for (const float begin : {-3 * kPi / 4, kPi / 4})
            {
                AddArc(outline, m_middle, half - ring, high - ring, begin + free, kPi - 2 * free, true);
                outline.Close();
            }
            return outline;
        }
        if (Is("pie"sv) || Is("chord"sv))
        {
            const float begin = Angle("adj1"sv, Is("pie"sv) ? 0.0f : 45.0f);
            AddArc(outline, m_middle, half, high, begin, Between(begin, Angle("adj2"sv, 270)), true);
            if (Is("pie"sv))
            {
                outline.LineTo(m_middle.x, m_middle.y);
            }
            outline.Close();
            return outline;
        }
        if (Is("pieWedge"sv))
        {
            AddArc(outline, {right, bottom}, m_width, m_height, kPi, kQuarter, true);
            outline.LineTo(right, bottom);
            outline.Close();
            return outline;
        }
        if (Is("blockArc"sv) || Is("circularArrow"sv))
        {
            const bool isArrow = Is("circularArrow"sv);
            const float ring = m_shorter * (isArrow ? 0.125f : Number("adj3"sv, 0.25f, 0, 0.5f));
            const float begin = isArrow ? kPi : Angle("adj1"sv, 180);
            const float end = isArrow ? -0.35f : Angle("adj2"sv, 0);
            const float sweep = Between(begin, end);
            AddArc(outline, m_middle, half, high, begin, sweep, true);
            if (isArrow)
            {
                // The tip is a little farther.
                const auto at = [&](float angle, float inside) {
                    return Point{m_middle.x + (half - inside) * std::cos(angle),
                                 m_middle.y + (high - inside) * std::sin(angle)};
                };
                const Point corner = at(end, -ring / 2);
                const Point tip = at(end + 0.35f, ring / 2);
                const Point other = at(end, 1.5f * ring);
                outline.LineTo(corner.x, corner.y);
                outline.LineTo(tip.x, tip.y);
                outline.LineTo(other.x, other.y);
            }
            AddArc(outline, m_middle, half - ring, high - ring, begin + sweep, -sweep, false);
            outline.Close();
            return outline;
        }
        if (Is("teardrop"sv))
        {
            const float tip = Number("adj"sv, 1, 0, 2);
            const Point end = {m_middle.x + half * tip, m_middle.y - high * tip};
            AddArc(outline, m_middle, half, high, 0, 3 * kQuarter, true);
            outline.CurveTo({(m_middle.x + end.x) / 2, top}, end);
            outline.CurveTo({right, (m_middle.y + end.y) / 2}, {right, m_middle.y});
            outline.Close();
            return outline;
        }
        if (Is("heart"sv))
        {
            const float outer = m_width * 49 / 48;
            const float inner = m_width * 10 / 48;
            const float above = top - m_height / 3;
            const float notch = top + m_height / 4;
            outline.MoveTo(m_middle.x, notch);
            outline.CurveTo({m_middle.x + inner, above}, {m_middle.x + outer, notch}, {m_middle.x, bottom});
            outline.CurveTo({m_middle.x - outer, notch}, {m_middle.x - inner, above}, {m_middle.x, notch});
            outline.Close();
            return outline;
        }
        if (Is("moon"sv))
        {
            const float thick = Number("adj"sv, 0.5f, 0, 0.875f);
            AddArc(outline, {right, m_middle.y}, m_width, high, kQuarter, kPi, true);
            AddArc(outline, {right, m_middle.y}, m_width * (1 - thick), high, -kQuarter, -kPi, false);
            outline.Close();
            return outline;
        }
        if (Is("sun"sv))
        {
            const float inside = 0.5f - Number("adj"sv, 0.25f, 0.125f, 0.46875f);
            outline = MakeEllipse({m_middle.x - inside * m_width, m_middle.y - inside * m_height,
                                   m_middle.x + inside * m_width, m_middle.y + inside * m_height});
            for (int i = 0; i < 8; ++i)
            {
                const float angle = kPi / 4 * static_cast<float>(i);
                const auto at = [&](float turn, float away) {
                    return Point{0.5f + away * std::cos(angle + turn), 0.5f + away * std::sin(angle + turn)};
                };
                const float root = inside + 0.04f;
                Append(outline, MakePolygon(m_frame, {at(-0.28f, root), at(0, 0.5f), at(0.28f, root)}));
            }
            return outline;
        }
        if (Is("cloud"sv) || Is("cloudCallout"sv))
        {
            return MakeCloud();
        }
        if (Is("wave"sv) || Is("doubleWave"sv) || Is("flowChartPunchedTape"sv))
        {
            const float swing =
                m_height *
                (Is("flowChartPunchedTape"sv) ? 0.1f : Number("adj1"sv, Is("wave"sv) ? 0.125f : 0.0625f, 0, 0.2f));
            const int waves = Is("doubleWave"sv) ? 2 : 1;
            const float length = m_width / static_cast<float>(waves);
            const auto wave = [&](float from, float level, float direction) {
                for (int i = 0; i < waves; ++i)
                {
                    const float x = from + direction * length * static_cast<float>(i);
                    const float up = swing * 10 / 3 * direction;
                    outline.CurveTo({x + direction * length / 3, level - up},
                                    {x + direction * length * 2 / 3, level + up}, {x + direction * length, level});
                }
            };
            outline.MoveTo(left, top + swing);
            wave(left, top + swing, 1);
            outline.LineTo(right, bottom - swing);
            wave(right, bottom - swing, -1);
            outline.Close();
            return outline;
        }
        if (Is("flowChartDocument"sv) || Is("flowChartMultidocument"sv))
        {
            outline.MoveTo(left, top);
            outline.LineTo(right, top);
            outline.LineTo(right, bottom - 0.2f * m_height);
            outline.CurveTo({left + half, bottom - 0.2f * m_height}, {left + half, bottom + 0.1f * m_height},
                            {left, bottom - 0.06f * m_height});
            outline.Close();
            return outline;
        }
        return std::nullopt;
    }

    // Eleven parts of ellipses, one after the other, in a square with sides of 43200
    Outline MakeCloud() const
    {
        struct Part
        {
            float width;
            float height;
            float begin; // in degrees
            float sweep;
        };
        constexpr Part kParts[] = {
            {6753, 9190, -190.488f, 123.781f}, {5333, 7267, -144.102f, 89.945f},  {4365, 5945, -145.808f, 99.723f},
            {4857, 6595, -130.986f, 117.242f}, {5333, 7273, -78.709f, 109.027f},  {6775, 9220, -46.267f, 130.269f},
            {5785, 7867, 0.625f, 114.033f},    {6752, 9215, 22.452f, 115.173f},   {7720, 10543, 66.243f, 75.711f},
            {4360, 5918, -274.942f, 146.736f}, {4345, 5945, -246.829f, 152.519f},
        };
        const float x = m_width / 43'200;
        const float y = m_height / 43'200;
        Point now = {3900, 14370};
        Outline outline;
        for (const Part& part : kParts)
        {
            const float begin = ToCircle(part.begin * kPi / 180, part.width, part.height);
            const float end = ToCircle((part.begin + part.sweep) * kPi / 180, part.width, part.height);
            const Point middle = {now.x - part.width * std::cos(begin), now.y - part.height * std::sin(begin)};
            AddArc(outline, {m_frame.left + middle.x * x, m_frame.top + middle.y * y}, part.width * x, part.height * y,
                   begin, end - begin, outline.steps.empty());
            now = {middle.x + part.width * std::cos(end), middle.y + part.height * std::sin(end)};
        }
        outline.Close();
        if (Is("cloudCallout"sv))
        {
            // Three small clouds on the way to somebody's head
            const Point tip = {Number("adj1"sv, -0.20833f), Number("adj2"sv, 0.625f)};
            const float distance = std::max(std::hypot(tip.x, tip.y), 0.01f);
            for (const float part : {0.15f, 0.55f, 0.95f})
            {
                const float away = 0.5f + std::max(distance - 0.5f, 0.0f) * part;
                const Point middle = {m_middle.x + tip.x / distance * away * m_width,
                                      m_middle.y + tip.y / distance * away * m_height};
                const float radius = m_shorter * (0.075f - 0.05f * part);
                Append(outline,
                       MakeEllipse({middle.x - radius, middle.y - radius, middle.x + radius, middle.y + radius}));
            }
        }
        return outline;
    }

    // --- Those with lines on them -----------------------------------------------------------------------------------

    std::optional<Outline> MakeWithLines()
    {
        const auto [left, top, right, bottom] = m_frame;
        Outline outline;
        if (Is("can"sv) || Is("flowChartMagneticDisk"sv) || Is("flowChartMagneticDrum"sv))
        {
            const bool isLying = Is("flowChartMagneticDrum"sv);
            const float lid =
                isLying ? m_width / 6 : std::min(m_shorter * Number("adj"sv, 0.25f, 0, 1) / 2, m_height / 2);
            if (isLying)
            {
                AddArc(outline, {right - lid, m_middle.y}, lid, m_height / 2, -kQuarter, kPi, true);
                AddArc(outline, {left + lid, m_middle.y}, lid, m_height / 2, kQuarter, kPi, false);
                outline.Close();
                outline.TraceFrom(right - lid, bottom);
                AddArc(outline, {right - lid, m_middle.y}, lid, m_height / 2, kQuarter, kPi, false);
                return outline;
            }
            AddArc(outline, {m_middle.x, top + lid}, m_width / 2, lid, kPi, kPi, true);
            AddArc(outline, {m_middle.x, bottom - lid}, m_width / 2, lid, 0, kPi, false);
            outline.Close();
            outline.TraceFrom(right, top + lid);
            AddArc(outline, {m_middle.x, top + lid}, m_width / 2, lid, 0, kPi, false);
            return outline;
        }
        if (Is("cube"sv))
        {
            const float x = m_shorter * Number("adj"sv, 0.25f, 0, 1) / m_width;
            const float y = m_shorter * Number("adj"sv, 0.25f, 0, 1) / m_height;
            outline = MakePolygon(m_frame, {{0, y}, {x, 0}, {1, 0}, {1, 1 - y}, {1 - x, 1}, {0, 1}});
            Trace(outline, {{0, y}, {1 - x, y}, {1 - x, 1}});
            Trace(outline, {{1 - x, y}, {1, 0}});
            return outline;
        }
        if (Is("foldedCorner"sv))
        {
            const float x = m_shorter * Number("adj"sv, 0.16667f, 0, 0.5f) / m_width;
            const float y = m_shorter * Number("adj"sv, 0.16667f, 0, 0.5f) / m_height;
            outline = MakePolygon(m_frame, {{0, 0}, {1, 0}, {1, 1 - y}, {1 - x, 1}, {0, 1}});
            Trace(outline, {{1 - x, 1}, {1 - x * 0.8f, 1 - y * 0.8f}, {1, 1 - y}});
            return outline;
        }
        if (Is("smileyFace"sv))
        {
            outline = MakeEllipse(m_frame);
            for (const float x : {0.32f, 0.68f})
            {
                const Point eye = {left + x * m_width, top + 0.35f * m_height};
                Append(outline, MakeEllipse({eye.x - 0.052f * m_width, eye.y - 0.052f * m_height,
                                             eye.x + 0.052f * m_width, eye.y + 0.052f * m_height}));
            }
            const float smile = Number("adj"sv, 0.04653f, -0.05f, 0.05f) * m_height;
            const float mouth = top + 0.765f * m_height - smile;
            outline.TraceFrom(left + 0.23f * m_width, mouth);
            outline.CurveTo({left + 0.37f * m_width, mouth + 2.7f * smile},
                            {left + 0.63f * m_width, mouth + 2.7f * smile}, {left + 0.77f * m_width, mouth});
            return outline;
        }
        if (Is("flowChartPredefinedProcess"sv) || Is("flowChartInternalStorage"sv))
        {
            const bool isStore = Is("flowChartInternalStorage"sv);
            outline = Outline::Around(m_frame);
            Trace(outline, {{0.125f, 0}, {0.125f, 1}});
            Trace(outline,
                  {isStore ? Point{0, 0.125f} : Point{0.875f, 0}, isStore ? Point{1, 0.125f} : Point{0.875f, 1}});
            return outline;
        }
        if (Is("flowChartSummingJunction"sv) || Is("flowChartOr"sv))
        {
            const bool isOr = Is("flowChartOr"sv);
            outline = MakeEllipse(m_frame);
            Trace(outline,
                  {isOr ? Point{0.5f, 0} : Point{0.146f, 0.146f}, isOr ? Point{0.5f, 1} : Point{0.854f, 0.854f}});
            Trace(outline,
                  {isOr ? Point{0, 0.5f} : Point{0.854f, 0.146f}, isOr ? Point{1, 0.5f} : Point{0.146f, 0.854f}});
            return outline;
        }
        if (Is("flowChartSort"sv))
        {
            outline = MakePolygon(m_frame, {{0.5f, 0}, {1, 0.5f}, {0.5f, 1}, {0, 0.5f}});
            Trace(outline, {{0, 0.5f}, {1, 0.5f}});
            return outline;
        }
        if (Is("ribbon"sv) || Is("ribbon2"sv) || Is("ellipseRibbon"sv) || Is("ellipseRibbon2"sv))
        {
            // Its middle is above or below both ends, which begin behind it.
            const bool isAbove = m_name.ends_with('2');
            const float step = Number("adj1"sv, 0.16667f, 0, 0.33333f);
            const float from = 0.5f - Number("adj2"sv, 0.5f, 0.25f, 0.75f) / 2;
            const float notch = (1 + step) / 2;
            const float fold = from + 0.125f;
            const auto at = [&](float x, float y) { return Point{x, isAbove ? y : 1 - y}; };
            outline =
                MakePolygon(m_frame, {at(0, 1), at(0.125f, notch), at(0, step), at(from, step), at(from, 0),
                                      at(1 - from, 0), at(1 - from, step), at(1, step), at(0.875f, notch), at(1, 1),
                                      at(1 - fold, 1), at(1 - fold, 1 - step), at(fold, 1 - step), at(fold, 1)});
            for (const bool isLeft : {true, false})
            {
                const auto beside = [&](float x, float y) { return at(isLeft ? x : 1 - x, y); };
                Trace(outline, {beside(from, step), beside(from, 1 - step), beside(fold, 1 - step)});
                Trace(outline, {beside(from, 1 - step), beside(fold, 1)});
            }
            return outline;
        }
        if (m_name.starts_with("borderCallout"sv))
        {
            // The line begins at a side of the box, and may have a corner or two.
            constexpr std::string_view kKeys[] = {"adj1", "adj2", "adj3", "adj4", "adj5", "adj6", "adj7", "adj8"};
            const int points = std::clamp(m_name.back() - '0', 1, 3) + 1;
            outline = Outline::Around(m_frame);
            for (int i = 0; i < points; ++i)
            {
                const float x = left + m_width * Number(kKeys[2 * i + 1], i == 0 ? -0.08333f : -0.38333f);
                const float y = top + m_height * Number(kKeys[2 * i], i == 0 ? 0.1875f : 1.125f);
                i == 0 ? outline.TraceFrom(x, y) : outline.LineTo(x, y);
            }
            return outline;
        }
        return std::nullopt;
    }

    std::string_view m_name;
    const std::map<std::string_view, float>& m_numbers;
    Frame m_frame;
    float m_width;
    float m_height;
    float m_shorter;
    Point m_middle;
    bool m_isOpen = false;
};

} // namespace

void AddArcTo(Outline& outline, Point from, float width, float height, float angle, bool isLarge, bool isClockwise,
              Point to)
{
    width = std::abs(width);
    height = std::abs(height);
    if (width < 1e-6f || height < 1e-6f || (from.x == to.x && from.y == to.y))
    {
        outline.LineTo(to.x, to.y);
        return;
    }
    const float cosine = std::cos(angle);
    const float sine = std::sin(angle);
    const float x = (cosine * (from.x - to.x) + sine * (from.y - to.y)) / 2;
    const float y = (cosine * (from.y - to.y) - sine * (from.x - to.x)) / 2;
    const float size = x * x / (width * width) + y * y / (height * height);
    if (size > 1)
    {
        width *= std::sqrt(size);
        height *= std::sqrt(size);
    }
    const float all = width * width * y * y + height * height * x * x;
    const float share = std::sqrt(std::max((width * width * height * height - all) / all, 0.0f)) *
                        (isLarge == isClockwise ? -1.0f : 1.0f);
    const Point middle = {share * width * y / height, -share * height * x / width};
    const Point center = {cosine * middle.x - sine * middle.y + (from.x + to.x) / 2,
                          sine * middle.x + cosine * middle.y + (from.y + to.y) / 2};
    const float begin = std::atan2((y - middle.y) / height, (x - middle.x) / width);
    float sweep = std::atan2((-y - middle.y) / height, (-x - middle.x) / width) - begin;
    sweep += isClockwise && sweep < 0 ? 2 * kPi : !isClockwise && sweep > 0 ? -2 * kPi : 0;
    const int steps = std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 24))));
    for (int i = 1; i <= steps; ++i)
    {
        const float at = begin + sweep * static_cast<float>(i) / static_cast<float>(steps);
        const Point place = {width * std::cos(at), height * std::sin(at)};
        outline.LineTo(center.x + cosine * place.x - sine * place.y, center.y + sine * place.x + cosine * place.y);
    }
}

float ToCircle(float angle, float width, float height) noexcept
{
    // It is still in the same quarter.
    const float other = std::atan2(width * std::sin(angle), height * std::cos(angle));
    return other + std::round((angle - other) / (2 * kPi)) * 2 * kPi;
}

void AddArc(Outline& outline, D2D1_POINT_2F middle, float width, float height, float begin, float sweep, bool isNew)
{
    // Nobody goes around more often than this, except in a damaged file.
    sweep = std::clamp(sweep, -4 * kPi, 4 * kPi);
    const int parts = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / kQuarter - 0.001f)));
    const float step = sweep / static_cast<float>(parts);
    const float pull = 4.0f / 3 * std::tan(step / 4);
    const auto at = [&](float angle, float along) {
        const float x = std::cos(angle) - along * std::sin(angle);
        const float y = std::sin(angle) + along * std::cos(angle);
        return D2D1_POINT_2F{middle.x + width * x, middle.y + height * y};
    };
    const D2D1_POINT_2F first = at(begin, 0);
    if (isNew)
    {
        outline.MoveTo(first.x, first.y);
    }
    else
    {
        outline.LineTo(first.x, first.y);
    }
    for (int i = 0; i < parts; ++i)
    {
        const float from = begin + step * static_cast<float>(i);
        outline.CurveTo(at(from, pull), at(from + step, -pull), at(from + step, 0));
    }
}

NamedOutline MakeNamedOutline(std::string_view name, const Frame& frame,
                              const std::map<std::string_view, float>& numbers)
{
    OutlineMaker maker(name, frame, numbers);
    NamedOutline named{.outline = maker.Make()};
    named.isOpen = maker.IsOpen();
    named.text = maker.TextFrame();
    return named;
}

} // namespace lc
