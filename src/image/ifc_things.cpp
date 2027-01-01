#include "pch.h"

#include "image/ifc_things.h"

#include <algorithm>

namespace lc::ifc
{

using namespace std::string_view_literals;
using step::Frame;
using step::Vector;

std::vector<uint32_t> Entity::Ids(size_t index) const
{
    const auto list = step::Split(step::Inside((*this)[index]));
    std::vector<uint32_t> ids(list.size());
    std::ranges::transform(list, ids.begin(), step::ToId);
    return ids;
}

// Most of a file can be points.
Vector ToVector(std::string_view list)
{
    std::string_view rest = step::Inside(list);
    const auto next = [&] {
        const size_t comma = std::min(rest.find(','), rest.size());
        const double number = step::ToNumber(step::Trim(rest.substr(0, comma)));
        rest.remove_prefix(std::min(comma + 1, rest.size()));
        return number;
    };
    const double x = next();
    const double y = next();
    return {x, y, next()};
}

File::File(std::string_view text) : m_things(step::ReadThings(text))
{
    for (const step::Thing& thing : m_things)
    {
        if (step::NameOf(thing.text) != "IFCUNITASSIGNMENT"sv)
        {
            continue;
        }
        for (const uint32_t id : Read(thing.text).Ids(0))
        {
            const Entity unit = Find(id);
            if (unit.name == "IFCCONVERSIONBASEDUNIT"sv && unit[1] == ".PLANEANGLEUNIT."sv)
            {
                // The first value is IFCPLANEANGLEMEASURE(0.017453292519943295).
                const double factor = step::ToNumber(step::Inside(Find(unit.Id(3))[0]));
                m_radians = factor > 0 ? factor : step::kTurn / 360;
            }
        }
    }
}

Vector File::ReadVector(uint32_t id) const
{
    return ToVector(step::Inside(step::FindThing(m_things, id))); // IFCCARTESIANPOINT((1.,2.,3.))
}

Frame File::ReadFrame(uint32_t id) const
{
    const Entity place = Find(id);
    Frame frame{.origin = ReadVector(place.Id(0))};
    const bool isFlat = place.name == "IFCAXIS2PLACEMENT2D"sv;
    const uint32_t axis = isFlat ? 0 : place.Id(1);
    const uint32_t reference = isFlat ? place.Id(1) : place.Id(2);
    if (axis != 0)
    {
        const Vector up = Normalize(ReadVector(axis));
        frame.z = Length(up) > 0 ? up : frame.z;
    }
    Vector across = reference != 0 ? ReadVector(reference) : Vector{1, 0, 0};
    across = across - frame.z * Dot(across, frame.z);
    if (Length(across) < 1e-9)
    {
        across = std::abs(frame.z.x) < 0.9 ? Vector{1, 0, 0} : Vector{0, 1, 0};
        across = across - frame.z * Dot(across, frame.z);
    }
    frame.x = Normalize(across);
    frame.y = Cross(frame.z, frame.x);
    return frame;
}

Frame File::ReadOperator(uint32_t id) const
{
    const Entity change = Find(id);
    const bool isFlat = change.name.starts_with("IFCCARTESIANTRANSFORMATIONOPERATOR2D"sv);
    const bool isUneven = change.name.ends_with("NONUNIFORM"sv);
    const auto directionAt = [&](size_t index) {
        return change.Id(index) != 0 ? Normalize(ReadVector(change.Id(index))) : Vector();
    };
    Frame frame{.origin = ReadVector(change.Id(2))};
    if (const Vector up = isFlat ? Vector() : directionAt(4); Length(up) > 0)
    {
        frame.z = up;
    }
    const auto across = [&](const Vector& wanted, const Vector& usual) {
        const Vector flat = wanted - frame.z * Dot(wanted, frame.z);
        return Length(flat) > 1e-6 ? Normalize(flat) : usual;
    };
    const Vector other = std::abs(frame.z.x) < 0.9 ? Vector{1, 0, 0} : Vector{0, 1, 0};
    frame.x = across(directionAt(0), across(other, frame.x));
    // The second one may also go the other way, as in a mirror.
    const Vector left = Cross(frame.z, frame.x);
    frame.y = Dot(directionAt(1), left) < 0 ? left * -1 : left;
    const auto scaleAt = [&](size_t index, double usual) {
        return change.Number(index) != 0 ? change.Number(index) : usual;
    };
    const double scale = scaleAt(3, 1);
    const size_t next = isFlat ? 4 : 5;
    frame.x = frame.x * scale;
    frame.y = frame.y * (isUneven ? scaleAt(next, scale) : scale);
    frame.z = frame.z * (isUneven && !isFlat ? scaleAt(next + 1, scale) : isFlat ? 1 : scale);
    return frame;
}

void File::Work(uint64_t steps)
{
    constexpr uint64_t kMostWork = 4'000'000'000;
    m_work += std::min(steps, kMostWork);
    THROW_HR_IF(HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), m_work > kMostWork);
}

void File::Cut(step::Solid& solid, const step::Block& tool)
{
    constexpr uint64_t kMostCuts = 2'000'000'000;
    if (m_cuts < kMostCuts)
    {
        const uint64_t steps = std::min(step::Cut(solid, tool), kMostCuts);
        m_cuts += steps;
        Work(steps);
    }
}

} // namespace lc::ifc
