#include "pch.h"

#include "electronics/circuit.h"

#include <algorithm>

namespace lc
{

// It only takes something away. Nobody sees how far that goes.
static bool IsPaper(uint32_t color) noexcept
{
    return color == 0xffffffff;
}

void Circuit::AddLine(PlanPlaces line, uint32_t color, double width)
{
    if (!line.empty())
    {
        if (!IsPaper(color))
        {
            m_edges.Add(line, width / 2);
        }
        m_things.push_back({.places = std::move(line), .color = color, .width = width});
    }
}

void Circuit::AddArea(PlanPlaces area, uint32_t color)
{
    if (area.size() > 2)
    {
        if (!IsPaper(color))
        {
            m_edges.Add(area);
        }
        m_things.push_back({.places = std::move(area), .color = color, .isArea = true});
    }
}

void Circuit::AddLabel(PlanLabel label, uint32_t color)
{
    if (!label.text.empty() && label.height > 0)
    {
        m_edges.Add({label.place}, label.height);
        m_things.push_back({.color = color, .label = std::move(label)});
    }
}

void Circuit::Repeat(size_t first, const PlanPlaces& places)
{
    constexpr size_t kMost = 3'000'000;
    const size_t last = m_things.size();
    for (const PlanPlace& place : places)
    {
        for (size_t i = first; i < last && m_things.size() < kMost; ++i)
        {
            Thing thing = m_things[i];
            for (PlanPlace& each : thing.places)
            {
                each = {each.x + place.x, each.y + place.y};
            }
            if (!IsPaper(thing.color))
            {
                m_edges.Add(thing.places);
            }
            m_things.push_back(std::move(thing));
        }
    }
}

std::unique_ptr<PictureReader> Circuit::Finish(float thinnest) const
{
    Plan plan(m_edges, thinnest);
    // Those that follow each other and look the same are drawn together.
    std::vector<PlanPlaces> together;
    for (size_t i = 0; i < m_things.size(); ++i)
    {
        const Thing& thing = m_things[i];
        if (thing.label)
        {
            plan.AddLabel(*thing.label, thing.color);
            continue;
        }
        together.push_back(thing.places);
        const Thing* const next = i + 1 < m_things.size() ? &m_things[i + 1] : nullptr;
        const bool goesOn = next && !next->label && next->isArea == thing.isArea && next->color == thing.color &&
                            next->width == thing.width;
        if (goesOn)
        {
            continue;
        }
        if (thing.isArea)
        {
            plan.AddAreas(together, thing.color, true);
        }
        else
        {
            plan.AddLines(together, thing.width, thing.color);
        }
        together.clear();
    }
    return plan.Finish();
}

} // namespace lc
