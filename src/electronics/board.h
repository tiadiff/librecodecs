#pragma once

// Draws circuit boards as they look from above when somebody has made them: green, with golden pads and white letters.

#include "electronics/plan.h"

#include <array>

namespace lc
{

class Board
{
public:
    enum class Layer : uint8_t
    {
        Copper, // below the green
        Print,
        Pad,
        Count,
    };

    // The pieces of its edge can come in any order.
    void AddEdge(PlanPlaces line);
    void AddLine(Layer layer, const PlanPlaces& line, double width);
    void AddArea(Layer layer, const PlanPlaces& area);
    void AddLabel(PlanLabel label) { m_labels.push_back(std::move(label)); }
    // Round, or longer in one direction
    void AddHole(const PlanPlace& middle, double width, double height, double angle = 0);

    // Throws when there is nothing to see.
    std::unique_ptr<PictureReader> Finish();

private:
    struct Lines
    {
        double width = 0;
        std::vector<PlanPlaces> lines;
    };
    static constexpr auto kLayers = static_cast<size_t>(Layer::Count);

    std::vector<PlanPlaces> JoinEdges() const;
    PlanEdges FindEdges(std::vector<PlanPlaces>& areas) const;

    std::vector<PlanPlaces> m_edges;
    std::array<std::vector<Lines>, kLayers> m_lines;
    std::array<std::vector<PlanPlaces>, kLayers> m_areas;
    std::vector<PlanLabel> m_labels;
    std::vector<PlanPlaces> m_holes;
};

} // namespace lc
