#include "pch.h"

#include "electronics/plan.h"
#include "office/bytes.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace lc
{
namespace
{

constexpr double kDegree = std::numbers::pi / 180;
constexpr float kLongest = 900; // points
constexpr float kMargin = 18;

} // namespace

PlanTurn PlanTurn::By(double degrees, const PlanPlace& middle, bool isMirrored) noexcept
{
    const double cosine = std::cos(degrees * kDegree);
    const double sine = std::sin(degrees * kDegree);
    const double side = isMirrored ? -1 : 1;
    return {side * cosine, sine, -side * sine, cosine, middle};
}

PlanPlaces MakeArc(const PlanPlace& middle, double radius, double begin, double end)
{
    constexpr double kStep = 7.5;
    constexpr double kMost = 720;
    end = std::clamp(end, begin - kMost, begin + kMost);
    const int steps = std::max(1, static_cast<int>(std::ceil(std::abs(end - begin) / kStep)));
    PlanPlaces places;
    for (int i = 0; i <= steps; ++i)
    {
        const double angle = (begin + (end - begin) * i / steps) * kDegree;
        places.push_back({middle.x + radius * std::cos(angle), middle.y - radius * std::sin(angle)});
    }
    return places;
}

PlanPlaces MakeArc(const PlanPlace& first, const PlanPlace& middle, const PlanPlace& last)
{
    // The middle of the circle has the same distance to all of them.
    const double ax = middle.x - first.x;
    const double ay = middle.y - first.y;
    const double bx = last.x - first.x;
    const double by = last.y - first.y;
    const double area = 2 * (ax * by - ay * bx);
    if (std::abs(area) < 1e-9)
    {
        return {first, middle, last};
    }
    const double a = ax * ax + ay * ay;
    const double b = bx * bx + by * by;
    const PlanPlace center = {first.x + (by * a - ay * b) / area, first.y + (ax * b - bx * a) / area};
    const auto angleOf = [&](const PlanPlace& place) {
        return std::atan2(center.y - place.y, place.x - center.x) / kDegree;
    };
    const double begin = angleOf(first);
    const auto behind = [&](double angle) { return angle < begin ? angle + 360 : angle; };
    double end = behind(angleOf(last));
    end -= behind(angleOf(middle)) > end ? 360 : 0; // It goes the other way round.
    PlanPlaces places = MakeArc(center, std::hypot(first.x - center.x, first.y - center.y), begin, end);
    places.front() = first;
    places.back() = last;
    return places;
}

PlanPlaces MakeCircle(const PlanPlace& middle, double radius)
{
    PlanPlaces places = MakeArc(middle, radius, 0, 360);
    places.back() = places.front();
    return places;
}

PlanPlaces MakeCurve(const PlanPlaces& places)
{
    constexpr int kSteps = 16;
    PlanPlaces curve;
    for (int i = 0; i <= kSteps && places.size() == 4; ++i)
    {
        const double t = static_cast<double>(i) / kSteps;
        const std::array<double, 4> shares = {(1 - t) * (1 - t) * (1 - t), 3 * t * (1 - t) * (1 - t),
                                              3 * t * t * (1 - t), t * t * t};
        PlanPlace& place = curve.emplace_back();
        for (size_t each = 0; each < shares.size(); ++each)
        {
            place.x += shares[each] * places[each].x;
            place.y += shares[each] * places[each].y;
        }
    }
    return curve;
}

void PlanEdges::Add(const PlanPlaces& places, double around) noexcept
{
    for (const PlanPlace& place : places)
    {
        least = {std::min(least.x, place.x - around), std::min(least.y, place.y - around)};
        most = {std::max(most.x, place.x + around), std::max(most.y, place.y + around)};
    }
}

Plan::Plan(const PlanEdges& edges, float thinnest) : m_thinnest(thinnest)
{
    constexpr double kFarthest = 100'000;
    const double longer = std::max(edges.Width(), edges.Height());
    Require(!edges.IsEmpty() && longer > 0 && longer < kFarthest && edges.least.x > -kFarthest &&
            edges.least.y > -kFarthest && edges.least.x < kFarthest && edges.least.y < kFarthest);
    m_scale = (kLongest - 2 * kMargin) / longer;
    m_corner = {edges.least.x - kMargin / m_scale, edges.least.y - kMargin / m_scale};
    m_whole = {0, 0, static_cast<float>(edges.Width() * m_scale) + 2 * kMargin,
               static_cast<float>(edges.Height() * m_scale) + 2 * kMargin};
    m_page = std::make_unique<PrintedPage>(m_whole.right, m_whole.bottom);
}

D2D1_POINT_2F Plan::ToPoint(const PlanPlace& place) const noexcept
{
    constexpr double kBeyond = 10 * kLongest; // Nothing that far away is seen.
    return {static_cast<float>(std::clamp((place.x - m_corner.x) * m_scale, -kBeyond, kBeyond)),
            static_cast<float>(std::clamp((place.y - m_corner.y) * m_scale, -kBeyond, kBeyond))};
}

void Plan::AddLines(const std::vector<PlanPlaces>& lines, double width, uint32_t color)
{
    Outline outline;
    for (const PlanPlaces& line : lines)
    {
        for (size_t i = 0; i < line.size(); ++i)
        {
            const D2D1_POINT_2F next = ToPoint(line[i]);
            i == 0 ? outline.TraceFrom(next.x, next.y) : outline.LineTo(next.x, next.y);
        }
        if (line.size() == 1)
        {
            const D2D1_POINT_2F only = ToPoint(line[0]);
            outline.LineTo(only.x + 0.01f, only.y); // A line without a length is a dot.
        }
    }
    m_page->Draw(std::move(outline),
                 {.color = color, .width = std::max(static_cast<float>(width * m_scale), m_thinnest), .isRound = true});
}

void Plan::AddAreas(const std::vector<PlanPlaces>& areas, uint32_t color, bool isUnion)
{
    Outline outline;
    outline.isUnion = isUnion;
    for (const PlanPlaces& area : areas)
    {
        double around = 0; // Positive or negative, which says in which direction it goes.
        for (size_t i = 0; i < area.size(); ++i)
        {
            const PlanPlace& next = area[(i + 1) % area.size()];
            around += area[i].x * next.y - next.x * area[i].y;
        }
        for (size_t i = 0; i < area.size(); ++i)
        {
            const D2D1_POINT_2F next = ToPoint(area[isUnion && around < 0 ? area.size() - 1 - i : i]);
            i == 0 ? outline.MoveTo(next.x, next.y) : outline.LineTo(next.x, next.y);
        }
        if (!area.empty())
        {
            outline.Close();
        }
    }
    m_page->Fill(std::move(outline), {.color = color}, m_whole);
}

void Plan::AddLabel(const PlanLabel& label, uint32_t color)
{
    constexpr double kSmallest = 2.5;
    constexpr double kLargest = 300;
    constexpr double kLetters = 1.35; // how large a font is whose capital letters have a height of 1
    constexpr float kEnough = 4000;
    const double height = label.height * m_scale;
    if (!(height >= kSmallest && height <= kLargest) || label.text.empty())
    {
        return;
    }
    const auto size = static_cast<float>(height * kLetters);
    const LaidText text(m_typesetter, MakeList(MakeLine(label.text, size, color, false, Side::Left, 200)), kEnough);
    // Letters are never upside down. If they would be, they begin at the other side.
    double angle = std::fmod(label.angle, 360.0);
    angle += angle < 0 ? 360 : 0;
    const bool isTurned = angle > 91 && angle < 271;
    const auto shareBefore = [&](Side side) {
        const float share = side == Side::Middle ? 0.5f : side == Side::Right ? 1.0f : 0.0f;
        return isTurned ? 1 - share : share;
    };
    const D2D1_POINT_2F place = ToPoint(label.place);
    m_page->Turn(D2D1::Matrix3x2F::Rotation(static_cast<float>(isTurned ? 180 - angle : -angle)) *
                 D2D1::Matrix3x2F::Translation(place.x, place.y));
    text.Draw(*m_page, -text.Width() * shareBefore(label.across), -text.Height() * shareBefore(label.down));
    m_page->Turn(D2D1::Matrix3x2F::Identity());
}

} // namespace lc
