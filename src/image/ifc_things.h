#pragma once

// What files with models of buildings consist of: the industry foundation classes (IFC, ISO 16739) in the text of STEP
// files. Every kind of thing has the same values in the same order.

#include "image/solid.h"
#include "image/step_geometry.h"
#include "image/step_text.h"

namespace lc::ifc
{

struct Entity
{
    std::string_view name; // IFCWALL, for example
    std::vector<std::string_view> values;

    // Nothing if there are fewer
    std::string_view operator[](size_t index) const noexcept
    {
        return index < values.size() ? values[index] : std::string_view();
    }
    double Number(size_t index) const noexcept { return step::ToNumber((*this)[index]); }
    uint32_t Id(size_t index) const noexcept { return step::ToId((*this)[index]); }
    // Those of the things in a list
    std::vector<uint32_t> Ids(size_t index) const;
};

class File
{
public:
    explicit File(std::string_view text);

    std::span<const step::Thing> Things() const noexcept { return m_things; }
    static Entity Read(std::string_view text) { return {step::NameOf(text), step::Split(step::Inside(text))}; }
    // Nothing if there is none with this number
    Entity Find(uint32_t id) const { return Read(step::FindThing(m_things, id)); }
    std::string_view NameOf(uint32_t id) const noexcept { return step::NameOf(step::FindThing(m_things, id)); }

    // A point or a direction
    step::Vector ReadVector(uint32_t id) const;
    // Where something is, and how it is turned
    step::Frame ReadFrame(uint32_t id) const;
    // This one can also make something larger.
    step::Frame ReadOperator(uint32_t id) const;
    // Angles can be in degrees.
    double ToRadians(double angle) const noexcept { return angle * m_radians; }

    // Throws if there is so much to do that somebody must have made the file for that.
    void Work(uint64_t steps);
    // Leaves the body as it is if cutting has already taken too long. One can see what a building is without the last
    // of its windows.
    void Cut(step::Solid& solid, const step::Block& tool);

private:
    std::vector<step::Thing> m_things;
    double m_radians = 1; // of the unit for angles
    uint64_t m_work = 0;
    uint64_t m_cuts = 0; // the part of it that was for cutting
};

// (1.,2.,3.), for example
step::Vector ToVector(std::string_view list);

} // namespace lc::ifc
