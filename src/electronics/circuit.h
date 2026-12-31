#pragma once

// Draws circuits in the way in which programs show them: parts, wires between them, and their names. What machines get
// that make boards consists of the same things.

#include "common/brackets.h"
#include "common/xml.h"
#include "electronics/plan.h"

namespace lc
{

class Circuit
{
public:
    void AddLine(PlanPlaces line, uint32_t color, double width = 0);
    void AddArea(PlanPlaces area, uint32_t color);
    void AddLabel(PlanLabel label, uint32_t color);

    // Everything from there on is there again, at other places.
    size_t Count() const noexcept { return m_things.size(); }
    void Repeat(size_t first, const PlanPlaces& places);

    // Throws when there is nothing to see. No line is thinner than this, in points.
    std::unique_ptr<PictureReader> Finish(float thinnest = 1.35f) const;

private:
    struct Thing
    {
        PlanPlaces places;
        uint32_t color = 0;
        double width = 0;
        bool isArea = false;
        std::optional<PlanLabel> label;
    };

    std::vector<Thing> m_things;
    PlanEdges m_edges;
};

// The colours are those of KiCad.
constexpr uint32_t kWireInk = 0xff008a00;
constexpr uint32_t kBusInk = 0xff0000b0;
constexpr uint32_t kPartInk = 0xff840000;
constexpr uint32_t kPartPaper = 0xffffffc8;
constexpr uint32_t kNameInk = 0xff006464;
constexpr uint32_t kNoteInk = 0xff0000a8;
constexpr uint32_t kLabelInk = 0xff202020;

std::unique_ptr<PictureReader> DrawKicadCircuit(const Brackets& root);
std::unique_ptr<PictureReader> DrawEagleCircuit(const Xml& circuit);

} // namespace lc
