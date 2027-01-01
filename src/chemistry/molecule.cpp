#include "pch.h"

#include "chemistry/molecule.h"
#include "image/model_builder.h"
#include "image/model_reader.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <unordered_map>

namespace lc
{
namespace
{

using step::Vector;

// Colours that chemists have used for a long time, and measured lengths
constexpr Element kElements[] = {
    {"H", {236, 236, 236}, 0.31f},  {"D", {226, 226, 240}, 0.31f},  {"He", {217, 255, 255}, 0.28f},
    {"Li", {190, 128, 240}, 1.28f}, {"Be", {190, 230, 40}, 0.96f},  {"B", {250, 180, 170}, 0.84f},
    {"C", {110, 112, 118}, 0.76f},  {"N", {52, 86, 230}, 0.71f},    {"O", {226, 40, 34}, 0.66f},
    {"F", {130, 206, 80}, 0.57f},   {"Ne", {180, 226, 245}, 0.58f}, {"Na", {160, 92, 220}, 1.66f},
    {"Mg", {120, 220, 40}, 1.41f},  {"Al", {186, 162, 162}, 1.21f}, {"Si", {226, 190, 150}, 1.11f},
    {"P", {240, 130, 20}, 1.07f},   {"S", {232, 200, 50}, 1.05f},   {"Cl", {50, 200, 50}, 1.02f},
    {"Ar", {128, 209, 227}, 1.06f}, {"K", {143, 74, 206}, 2.03f},   {"Ca", {90, 200, 60}, 1.76f},
    {"Sc", {220, 220, 220}, 1.70f}, {"Ti", {188, 190, 196}, 1.60f}, {"V", {164, 164, 170}, 1.53f},
    {"Cr", {138, 153, 199}, 1.39f}, {"Mn", {156, 122, 199}, 1.39f}, {"Fe", {214, 104, 52}, 1.32f},
    {"Co", {230, 140, 160}, 1.26f}, {"Ni", {90, 206, 90}, 1.24f},   {"Cu", {200, 128, 51}, 1.32f},
    {"Zn", {125, 128, 176}, 1.22f}, {"Ga", {194, 143, 143}, 1.22f}, {"Ge", {112, 146, 146}, 1.20f},
    {"As", {189, 128, 227}, 1.19f}, {"Se", {240, 160, 20}, 1.20f},  {"Br", {160, 48, 38}, 1.20f},
    {"Kr", {92, 184, 209}, 1.16f},  {"Rb", {112, 46, 176}, 2.20f},  {"Sr", {60, 220, 40}, 1.95f},
    {"Y", {148, 230, 230}, 1.90f},  {"Zr", {148, 200, 200}, 1.75f}, {"Nb", {115, 194, 201}, 1.64f},
    {"Mo", {84, 181, 181}, 1.54f},  {"Ru", {36, 143, 143}, 1.46f},  {"Rh", {10, 125, 140}, 1.42f},
    {"Pd", {20, 105, 133}, 1.39f},  {"Ag", {192, 192, 196}, 1.45f}, {"Cd", {240, 210, 140}, 1.44f},
    {"In", {166, 117, 115}, 1.42f}, {"Sn", {102, 128, 128}, 1.39f}, {"Sb", {158, 99, 181}, 1.39f},
    {"Te", {212, 122, 0}, 1.38f},   {"I", {130, 20, 150}, 1.39f},   {"Xe", {66, 158, 176}, 1.40f},
    {"Cs", {87, 23, 143}, 2.44f},   {"Ba", {40, 190, 30}, 2.15f},   {"La", {112, 212, 255}, 2.07f},
    {"W", {50, 148, 214}, 1.62f},   {"Re", {58, 125, 171}, 1.51f},  {"Os", {58, 102, 150}, 1.44f},
    {"Ir", {40, 84, 135}, 1.41f},   {"Pt", {208, 208, 224}, 1.36f}, {"Au", {240, 200, 50}, 1.36f},
    {"Hg", {184, 184, 208}, 1.32f}, {"Pb", {87, 89, 97}, 1.46f},    {"Bi", {158, 79, 181}, 1.48f},
    {"U", {20, 143, 240}, 1.96f},
};

float LengthOf(const Vector& vector) noexcept
{
    return static_cast<float>(Length(vector));
}

// Something across to it, no matter in which direction
Vector AcrossTo(const Vector& way) noexcept
{
    return Normalize(Cross(way, std::abs(way.z) < 0.9 * Length(way) ? Vector{0, 0, 1} : Vector{1, 0, 0}));
}

// --- The view -------------------------------------------------------------------------------------------------------

// Turns something so that one sees most of it: its longest side goes to the right, and its shortest one to the viewer.
class View
{
public:
    explicit View(const std::vector<Vector>& places)
    {
        for (const Vector& place : places)
        {
            m_middle = m_middle + place * (1 / static_cast<double>(places.size()));
        }
        // How far the places are spread in every direction, and in two of them at the same time
        double spread[3][3]{};
        for (const Vector& place : places)
        {
            const Vector way = place - m_middle;
            const double parts[] = {way.x, way.y, way.z};
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                {
                    spread[i][j] += parts[i] * parts[j];
                }
            }
        }
        double axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        // Turns two directions at a time until nothing is spread in both of them (the method of Jacobi).
        constexpr int kEnough = 30;
        for (int round = 0; round < kEnough; ++round)
        {
            const int p = round % 3 == 2 ? 1 : 0;
            const int q = round % 3 == 0 ? 1 : 2;
            if (std::abs(spread[p][q]) < 1e-12)
            {
                continue;
            }
            const double angle = 0.5 * std::atan2(2 * spread[p][q], spread[q][q] - spread[p][p]);
            const double cosine = std::cos(angle);
            const double sine = std::sin(angle);
            const auto turn = [&](double& a, double& b) {
                const double first = cosine * a - sine * b;
                b = sine * a + cosine * b;
                a = first;
            };
            for (int i = 0; i < 3; ++i)
            {
                turn(spread[i][p], spread[i][q]);
            }
            for (int i = 0; i < 3; ++i)
            {
                turn(spread[p][i], spread[q][i]);
                turn(axes[i][p], axes[i][q]);
            }
        }
        std::array<int, 3> order = {0, 1, 2};
        std::ranges::sort(order, std::ranges::greater(), [&](int axis) { return spread[axis][axis]; });
        const auto axisAt = [&](int index) { return Vector{axes[0][index], axes[1][index], axes[2][index]}; };
        const Vector longest = Normalize(axisAt(order[0]));
        const Vector other = Normalize(axisAt(order[1]));
        const Vector shortest = Cross(longest, other);

        const Model::Point towards = ModelReader::TowardsViewer();
        const Vector viewer = Normalize(Vector{towards[0], towards[1], towards[2]});
        const Vector right = Normalize(Cross(Vector{0, 0, 1}, viewer));
        const Vector up = Cross(viewer, right);
        // Not exactly from the front, so that one can see how deep it is.
        constexpr double kTurned = 0.35;
        const Vector side = right * std::cos(kTurned) - viewer * std::sin(kTurned);
        const Vector front = right * std::sin(kTurned) + viewer * std::cos(kTurned);
        m_axes = {longest, other, shortest};
        m_goals = {side, up, front};
    }

    Vector operator()(const Vector& place) const noexcept { return Turn(place - m_middle); }
    Vector Turn(const Vector& way) const noexcept
    {
        return m_goals[0] * Dot(way, m_axes[0]) + m_goals[1] * Dot(way, m_axes[1]) + m_goals[2] * Dot(way, m_axes[2]);
    }

private:
    Vector m_middle;
    std::array<Vector, 3> m_axes;
    std::array<Vector, 3> m_goals;
};

// --- Shapes ---------------------------------------------------------------------------------------------------------

class Sculptor
{
public:
    explicit Sculptor(const Molecule& molecule) : m_molecule(molecule), m_view(PlacesOf(molecule)) {}

    Model Make()
    {
        AddAtoms();
        AddChains();
        for (const auto& [from, to] : m_molecule.edges)
        {
            constexpr double kThin = 0.04;
            AddStick(from, to, kThin, {120, 124, 132}, 6);
        }
        return std::move(m_builder).Finish(Model::Up::Third);
    }

private:
    static std::vector<Vector> PlacesOf(const Molecule& molecule)
    {
        std::vector<Vector> places;
        std::ranges::transform(molecule.atoms, std::back_inserter(places), &Atom::place);
        std::ranges::transform(molecule.links, std::back_inserter(places), &Link::middle);
        return places;
    }

    static Model::Point ToPoint(const Vector& vector) noexcept
    {
        return {static_cast<float>(vector.x), static_cast<float>(vector.y), static_cast<float>(vector.z)};
    }

    void AddTriangle(const std::array<Vector, 3>& corners, const std::array<Vector, 3>& normals,
                     const Model::Color& color)
    {
        m_builder.Add({ToPoint(corners[0]), ToPoint(corners[1]), ToPoint(corners[2])}, color, 1,
                      {ToPoint(normals[0]), ToPoint(normals[1]), ToPoint(normals[2])});
    }

    // Between two rings of corners
    void AddBand(const std::vector<Vector>& first, const std::vector<Vector>& second,
                 const std::vector<Vector>& firstNormals, const std::vector<Vector>& secondNormals,
                 const Model::Color& color)
    {
        for (size_t i = 0; i < first.size(); ++i)
        {
            const size_t next = (i + 1) % first.size();
            AddTriangle({first[i], first[next], second[next]},
                        {firstNormals[i], firstNormals[next], secondNormals[next]}, color);
            AddTriangle({first[i], second[next], second[i]}, {firstNormals[i], secondNormals[next], secondNormals[i]},
                        color);
        }
    }

    void AddBall(const Vector& middle, double radius, const Model::Color& color, int around)
    {
        const Vector place = m_view(middle);
        const int down = around / 2;
        const auto wayAt = [&](int i, int j) {
            const double side = 2 * std::numbers::pi * i / around;
            const double height = std::numbers::pi * j / down;
            return Vector{std::sin(height) * std::cos(side), std::sin(height) * std::sin(side), std::cos(height)};
        };
        for (int j = 0; j < down; ++j)
        {
            for (int i = 0; i < around; ++i)
            {
                const std::array<Vector, 4> ways = {wayAt(i, j), wayAt(i, j + 1), wayAt(i + 1, j + 1), wayAt(i + 1, j)};
                const auto at = [&](size_t index) { return place + ways[index] * radius; };
                if (j + 1 < down)
                {
                    AddTriangle({at(0), at(1), at(2)}, {ways[0], ways[1], ways[2]}, color);
                }
                if (j > 0)
                {
                    AddTriangle({at(0), at(2), at(3)}, {ways[0], ways[2], ways[3]}, color);
                }
            }
        }
    }

    void AddStick(const Vector& from, const Vector& to, double radius, const Model::Color& color, int around)
    {
        const Vector begin = m_view(from);
        const Vector end = m_view(to);
        const Vector way = Normalize(end - begin);
        const Vector right = AcrossTo(way);
        const Vector up = Cross(way, right);
        std::vector<Vector> normals;
        std::vector<Vector> first;
        std::vector<Vector> second;
        for (int i = 0; i < around; ++i)
        {
            const double angle = 2 * std::numbers::pi * i / around;
            normals.push_back(right * std::cos(angle) + up * std::sin(angle));
            first.push_back(begin + normals.back() * radius);
            second.push_back(end + normals.back() * radius);
        }
        AddBand(first, second, normals, normals, color);
    }

    // --- Small molecules --------------------------------------------------------------------------------------------

    void AddAtoms()
    {
        const std::vector<Atom>& atoms = m_molecule.atoms;
        constexpr size_t kLarge = 5000;
        const int around = atoms.size() > kLarge ? 8 : atoms.size() > 600 ? 12 : 22;
        const int sides = std::max(around / 2, 6);
        const auto strandsOf = [](const Bond& bond) { return bond.order == 2 || bond.order == 3 ? bond.order : 1; };
        const bool hasChains = !m_molecule.links.empty();
        if (!hasChains && atoms.size() > kLarge)
        {
            // Avoid holding the old and new arrays together, especially in a 32-bit thumbnail server. A ball lacks
            // one triangle per sector at each pole. A strand has two sticks, a crystal edge just one with six sides.
            size_t strands = 0;
            for (const Bond& bond : m_molecule.bonds)
            {
                strands += strandsOf(bond);
            }
            m_builder.Expect(atoms.size() * around * (around - 2) + strands * 4 * sides + m_molecule.edges.size() * 12);
        }
        for (const Atom& atom : atoms)
        {
            const Element& element = FindElement(atom.element);
            const double radius = atom.element == "H" ? 0.24 : 0.2 + 0.24 * std::min(element.radius, 1.6f);
            AddBall(atom.place, hasChains ? 1.4 * radius : radius, element.color, around);
        }
        // Next to a double bond, there is something in the same plane.
        std::vector<Vector> planes(atoms.size());
        for (const Bond& bond : m_molecule.bonds)
        {
            const Vector way = atoms[bond.second].place - atoms[bond.first].place;
            for (const size_t end : {bond.first, bond.second})
            {
                const Vector normal = Cross(way, planes[end]);
                planes[end] = Length(planes[end]) == 0 ? way : Length(normal) > 0.1 ? planes[end] : way;
            }
        }
        for (const Bond& bond : m_molecule.bonds)
        {
            const Atom& first = atoms[bond.first];
            const Atom& second = atoms[bond.second];
            const Vector way = second.place - first.place;
            Vector normal = Cross(way, planes[bond.first]);
            normal = Length(normal) < 0.1 ? Cross(way, planes[bond.second]) : normal;
            const Vector side = Length(normal) < 0.1 ? AcrossTo(way) : Normalize(Cross(normal, way));
            const int count = strandsOf(bond);
            const double radius = (count > 1 ? 0.075 : 0.12) * (hasChains ? 1.3 : 1);
            for (int i = 0; i < count; ++i)
            {
                const Vector moved = side * (0.21 * (i - (count - 1) / 2.0));
                const Vector middle = (first.place + second.place) * 0.5 + moved;
                AddStick(first.place + moved, middle, radius, FindElement(first.element).color, sides);
                AddStick(middle, second.place + moved, radius, FindElement(second.element).color, sides);
            }
        }
    }

    // --- Long chains ------------------------------------------------------------------------------------------------

    static Model::Color Rainbow(double share) noexcept
    {
        constexpr std::array<Model::Color, 6> kColors = {
            {{58, 76, 200}, {40, 150, 210}, {60, 176, 110}, {226, 206, 60}, {240, 140, 40}, {214, 50, 46}}};
        const double place = std::clamp(share, 0.0, 1.0) * (kColors.size() - 1);
        const size_t index = std::min(static_cast<size_t>(place), kColors.size() - 2);
        Model::Color color{};
        for (size_t i = 0; i < color.size(); ++i)
        {
            const double part = place - static_cast<double>(index);
            color[i] = static_cast<uint8_t>(kColors[index][i] * (1 - part) + kColors[index + 1][i] * part);
        }
        return color;
    }

    void AddChains()
    {
        const std::vector<Link>& links = m_molecule.links;
        std::vector<std::string> chains;
        for (const Link& link : links)
        {
            if (std::ranges::find(chains, link.chain) == chains.end() && chains.size() < 200)
            {
                chains.push_back(link.chain);
            }
        }
        constexpr std::array<Model::Color, 10> kChains = {{{86, 140, 200},
                                                           {226, 146, 64},
                                                           {100, 172, 96},
                                                           {204, 92, 92},
                                                           {150, 120, 190},
                                                           {150, 116, 96},
                                                           {220, 144, 192},
                                                           {150, 156, 162},
                                                           {196, 188, 72},
                                                           {74, 182, 196}}};
        for (size_t begin = 0; begin < links.size();)
        {
            size_t end = begin + 1;
            const double farthest = links[begin].isNucleic ? 9 : 5;
            while (end < links.size() && links[end].chain == links[begin].chain &&
                   links[end].isNucleic == links[begin].isNucleic &&
                   Length(links[end].middle - links[end - 1].middle) < farthest)
            {
                ++end;
            }
            const auto number = static_cast<size_t>(std::ranges::find(chains, links[begin].chain) - chains.begin());
            const auto colorAt = [&](size_t index) {
                return chains.size() == 1 ? Rainbow(static_cast<double>(index) / static_cast<double>(links.size()))
                                          : kChains[number % kChains.size()];
            };
            AddRibbon(std::span(links).subspan(begin, end - begin),
                      [&](size_t index) { return colorAt(begin + index); });
            begin = end;
        }
    }

    // A place between the second and the third one, without a corner anywhere (the curve of Catmull and Rom)
    static Vector Between(const std::array<Vector, 4>& places, double share) noexcept
    {
        const double square = share * share;
        const double cube = square * share;
        return (places[1] * 2 + (places[2] - places[0]) * share +
                (places[0] * 2 - places[1] * 5 + places[2] * 4 - places[3]) * square +
                (places[1] * 3 - places[0] - places[2] * 3 + places[3]) * cube) *
               0.5;
    }

    template <typename ColorAt>
    void AddRibbon(std::span<const Link> links, const ColorAt& colorAt)
    {
        const size_t count = links.size();
        const size_t all = m_molecule.links.size();
        const int steps = all > 20'000 ? 2 : all > 5000 ? 3 : all > 1500 ? 5 : 8;
        const int around = all > 20'000 ? 5 : all > 5000 ? 6 : 10;
        std::vector<Vector> places(count);
        std::vector<Vector> sides(count);
        for (size_t i = 0; i < count; ++i)
        {
            const Vector& before = links[i > 0 ? i - 1 : i].middle;
            const Vector& after = links[i + 1 < count ? i + 1 : i].middle;
            // Strands go up and down a bit, which looks better without that.
            const bool isStrand = links[i].fold == Link::Fold::Strand;
            places[i] = isStrand ? (before + links[i].middle * 2 + after) * 0.25 : links[i].middle;
            const Vector way = after - before;
            Vector side = links[i].across ? *links[i].across - links[i].middle
                                          : Cross(links[i].middle - before, after - links[i].middle);
            side = side - way * (Dot(side, way) / std::max(Dot(way, way), 1e-9));
            side = Length(side) > 1e-6 ? Normalize(side) : i > 0 ? sides[i - 1] : AcrossTo(way);
            sides[i] = i > 0 && Dot(side, sides[i - 1]) < 0 ? side * -1 : side; // Otherwise, it would be twisted.
            if (links[i].isNucleic && links[i].base)
            {
                AddBase(links[i], places[i]);
            }
        }
        if (count < 2)
        {
            return;
        }
        std::vector<Vector> lastRing;
        std::vector<Vector> lastNormals;
        for (size_t i = 0; i + 1 < count; ++i)
        {
            const auto at = [&](const std::vector<Vector>& list) {
                return std::array{list[i > 0 ? i - 1 : 0], list[i], list[i + 1], list[std::min(i + 2, count - 1)]};
            };
            const Model::Color color = colorAt(i);
            for (int step = i == 0 ? 0 : 1; step <= steps; ++step)
            {
                const double share = static_cast<double>(step) / steps;
                const Vector place = Between(at(places), share);
                const Vector next = Between(at(places), std::min(share + 0.05, 1.0));
                const Vector before = Between(at(places), std::max(share - 0.05, 0.0));
                const Vector way = Normalize(m_view.Turn(next - before));
                Vector wide = m_view.Turn(sides[i] * (1 - share) + sides[i + 1] * share);
                wide = Normalize(wide - way * Dot(wide, way));
                const Vector thin = Cross(way, wide);
                const auto [width, height] = SizeAt(links, i, share);
                std::vector<Vector> ring;
                std::vector<Vector> normals;
                const Vector middle = m_view(place);
                for (int corner = 0; corner < around; ++corner)
                {
                    const double angle = 2 * std::numbers::pi * corner / around;
                    ring.push_back(middle + wide * (width * std::cos(angle)) + thin * (height * std::sin(angle)));
                    normals.push_back(Normalize(wide * (std::cos(angle) / width) + thin * (std::sin(angle) / height)));
                }
                if (!lastRing.empty())
                {
                    AddBand(lastRing, ring, lastNormals, normals, color);
                }
                else
                {
                    AddEnd(ring, middle, way * -1, color);
                }
                lastRing = std::move(ring);
                lastNormals = std::move(normals);
            }
        }
        AddEnd(lastRing, m_view(places.back()), m_view.Turn(places[count - 1] - places[count - 2]), colorAt(count - 1));
    }

    void AddEnd(const std::vector<Vector>& ring, const Vector& middle, const Vector& way, const Model::Color& color)
    {
        const Vector normal = Normalize(way);
        for (size_t i = 0; i < ring.size(); ++i)
        {
            AddTriangle({middle, ring[i], ring[(i + 1) % ring.size()]}, {normal, normal, normal}, color);
        }
    }

    // Half of the width and of the height. Strands end like an arrow.
    static std::pair<double, double> SizeAt(std::span<const Link> links, size_t index, double share) noexcept
    {
        constexpr std::pair<double, double> kLoose = {0.32, 0.32};
        if (links[index].isNucleic)
        {
            return {0.9, 0.35};
        }
        const auto sizeOf = [](Link::Fold fold) {
            return fold == Link::Fold::Helix    ? std::pair(1.35, 0.26)
                   : fold == Link::Fold::Strand ? std::pair(1.15, 0.26)
                                                : kLoose;
        };
        const Link::Fold here = links[index].fold;
        const Link::Fold next = links[index + 1].fold;
        if (here == Link::Fold::Strand && next != Link::Fold::Strand)
        {
            constexpr double kTip = 1.9;
            return {kTip + (kLoose.first - kTip) * share, 0.26 + (kLoose.second - 0.26) * share};
        }
        const auto [width, height] = sizeOf(here);
        const auto [nextWidth, nextHeight] = sizeOf(next);
        const double part = std::clamp(2 * share - 0.5, 0.0, 1.0);
        return {width + (nextWidth - width) * part, height + (nextHeight - height) * part};
    }

    void AddBase(const Link& link, const Vector& place)
    {
        const Model::Color color = link.letter == 'A'                         ? Model::Color{214, 92, 80}
                                   : link.letter == 'T' || link.letter == 'U' ? Model::Color{92, 128, 212}
                                   : link.letter == 'G'                       ? Model::Color{96, 176, 104}
                                                                              : Model::Color{226, 196, 84};
        constexpr double kThick = 0.42;
        const Vector sugar = link.sugar.value_or(place);
        AddStick(place, sugar, 0.28, {170, 174, 180}, 6);
        AddStick(sugar, *link.base, kThick, color, 8);
        AddBall(*link.base, kThick, color, 8);
    }

    const Molecule& m_molecule;
    View m_view;
    ModelBuilder m_builder;
};

} // namespace

const Element& FindElement(std::string_view sign) noexcept
{
    static constexpr Element kUnknown = {"", {224, 100, 170}, 1.4f};
    const auto* const found = std::ranges::find(kElements, sign, &Element::sign);
    return found != std::end(kElements) ? *found : kUnknown;
}

void FindBonds(Molecule& molecule)
{
    // Only those in the same part of the room, or in the next one, can be close enough.
    constexpr double kPart = 3.2;
    constexpr double kTolerance = 0.42;
    const auto numberOf = [&](double x, double y, double z) {
        const auto part = [](double place) {
            return static_cast<uint64_t>(static_cast<int64_t>(std::floor(place))) & 0xfffff;
        };
        return part(x) << 40 | part(y) << 20 | part(z);
    };
    std::unordered_map<uint64_t, std::vector<size_t>> parts;
    const std::vector<Atom>& atoms = molecule.atoms;
    for (size_t i = 0; i < atoms.size(); ++i)
    {
        const Vector place = atoms[i].place * (1 / kPart);
        parts[numberOf(place.x, place.y, place.z)].push_back(i);
    }
    constexpr size_t kMostNeighbours = 12;
    constexpr size_t kMostTries = 400; // In a damaged file, everything can be in the same place.
    for (size_t i = 0; i < atoms.size(); ++i)
    {
        const Vector place = atoms[i].place * (1 / kPart);
        const float radius = FindElement(atoms[i].element).radius;
        size_t count = 0;
        size_t tries = 0;
        for (int part = 0; part < 27 && tries < kMostTries; ++part)
        {
            const auto found =
                parts.find(numberOf(place.x + part % 3 - 1, place.y + part / 3 % 3 - 1, place.z + part / 9 - 1));
            for (const size_t other : found != parts.end() ? found->second : std::vector<size_t>())
            {
                const float distance = LengthOf(atoms[other].place - atoms[i].place);
                const float longest =
                    radius + FindElement(atoms[other].element).radius + static_cast<float>(kTolerance);
                const bool areBothHydrogen = atoms[i].element == "H" && atoms[other].element == "H";
                if (other > i && distance > 0.4f && distance < longest && !areBothHydrogen &&
                    ++count <= kMostNeighbours)
                {
                    molecule.bonds.push_back({i, other});
                }
                if (++tries >= kMostTries)
                {
                    break;
                }
            }
        }
    }
}

Model MakeModel(const Molecule& molecule)
{
    return Sculptor(molecule).Make();
}

} // namespace lc
