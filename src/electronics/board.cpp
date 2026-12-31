#include "pch.h"

#include "electronics/board.h"
#include "office/bytes.h"

#include <algorithm>
#include <cmath>

namespace lc
{
namespace
{

double Distance(const PlanPlace& one, const PlanPlace& other) noexcept
{
    return std::hypot(one.x - other.x, one.y - other.y);
}

} // namespace

void Board::AddEdge(PlanPlaces line)
{
    if (line.size() > 1)
    {
        m_edges.push_back(std::move(line));
    }
}

void Board::AddLine(Layer layer, const PlanPlaces& line, double width)
{
    if (line.empty() || !(width > 0))
    {
        return;
    }
    // Most lines have the same few widths, and those that do are drawn together.
    std::vector<Lines>& all = m_lines[static_cast<size_t>(layer)];
    const auto found = std::ranges::find(all, width, &Lines::width);
    Lines& lines = found != all.end() ? *found : all.emplace_back(width);
    lines.lines.push_back(line);
}

void Board::AddArea(Layer layer, const PlanPlaces& area)
{
    if (area.size() > 2)
    {
        m_areas[static_cast<size_t>(layer)].push_back(area);
    }
}

void Board::AddHole(const PlanPlace& middle, double width, double height, double angle)
{
    const double shorter = std::min(width, height);
    if (!(shorter > 0))
    {
        return;
    }
    // Two halves of a circle, as far from each other as it is longer
    const double half = (std::max(width, height) - shorter) / 2;
    const PlanTurn turn = PlanTurn::By(angle + (width < height ? 90 : 0), middle);
    PlanPlaces hole;
    for (const double side : {1.0, -1.0})
    {
        const double begin = side > 0 ? -90 : 90;
        for (const PlanPlace& place : MakeArc({side * half, 0}, shorter / 2, begin, begin + 180))
        {
            hole.push_back(turn(place));
        }
    }
    m_holes.push_back(std::move(hole));
}

// Every line goes on where another one has ended. Areas come out of that, of which the smaller ones are cut out of the
// larger ones.
std::vector<PlanPlaces> Board::JoinEdges() const
{
    constexpr double kSame = 0.05;
    constexpr size_t kMost = 5000;
    std::vector<PlanPlaces> rest(m_edges.begin(),
                                 m_edges.begin() + static_cast<ptrdiff_t>(std::min(m_edges.size(), kMost)));
    std::vector<PlanPlaces> areas;
    while (!rest.empty())
    {
        PlanPlaces area = std::move(rest.back());
        rest.pop_back();
        while (Distance(area.front(), area.back()) > kSame)
        {
            const auto next = std::ranges::find_if(rest, [&](const PlanPlaces& line) {
                return Distance(line.front(), area.back()) <= kSame || Distance(line.back(), area.back()) <= kSame;
            });
            if (next == rest.end())
            {
                break;
            }
            if (Distance(next->front(), area.back()) > kSame)
            {
                std::ranges::reverse(*next);
            }
            area.insert(area.end(), next->begin() + 1, next->end());
            rest.erase(next);
        }
        if (area.size() > 2 && Distance(area.front(), area.back()) <= kSame)
        {
            areas.push_back(std::move(area));
        }
    }
    return areas;
}

// Some have no edge yet, or only a hole. Then the board is as large as everything on it.
PlanEdges Board::FindEdges(std::vector<PlanPlaces>& areas) const
{
    PlanEdges edges;
    std::ranges::for_each(areas, [&](const PlanPlaces& area) { edges.Add(area); });
    PlanEdges all;
    for (size_t layer = 0; layer < kLayers; ++layer)
    {
        for (const Lines& lines : m_lines[layer])
        {
            std::ranges::for_each(lines.lines, [&](const PlanPlaces& line) { all.Add(line, lines.width / 2); });
        }
        std::ranges::for_each(m_areas[layer], [&](const PlanPlaces& area) { all.Add(area); });
    }
    constexpr double kLeast = 0.2;
    const bool isPlausible =
        !edges.IsEmpty() && (all.IsEmpty() || edges.Width() * edges.Height() > kLeast * all.Width() * all.Height());
    if (isPlausible)
    {
        return edges;
    }
    Require(!all.IsEmpty());
    constexpr double kAround = 1;
    const PlanPlace least = {all.least.x - kAround, all.least.y - kAround};
    const PlanPlace most = {all.most.x + kAround, all.most.y + kAround};
    areas.push_back({least, {most.x, least.y}, most, {least.x, most.y}});
    edges.Add(areas.back());
    return edges;
}

std::unique_ptr<PictureReader> Board::Finish()
{
    constexpr uint32_t kMask = 0xff14603a;
    constexpr uint32_t kPrint = 0xfff6f6f2;
    constexpr std::array<uint32_t, kLayers> kColors = {0xff2a8551, kPrint, 0xffdcb865};
    std::vector<PlanPlaces> areas = JoinEdges();
    Plan plan(FindEdges(areas));
    plan.AddAreas(areas, kMask);
    for (size_t layer = 0; layer < kLayers; ++layer)
    {
        for (const PlanPlaces& area : m_areas[layer])
        {
            plan.AddAreas({area}, kColors[layer]);
        }
        for (const Lines& lines : m_lines[layer])
        {
            plan.AddLines(lines.lines, lines.width, kColors[layer]);
        }
        if (layer == static_cast<size_t>(Layer::Print))
        {
            constexpr size_t kMostLabels = 600;
            std::ranges::stable_sort(m_labels, std::greater(), &PlanLabel::height);
            m_labels.resize(std::min(m_labels.size(), kMostLabels));
            std::ranges::for_each(m_labels, [&](const PlanLabel& label) { plan.AddLabel(label, kPrint); });
        }
    }
    plan.AddAreas(m_holes, 0xffffffff);
    return plan.Finish();
}

} // namespace lc
