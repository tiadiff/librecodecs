#include "pch.h"

#include "chemistry/formula.h"
#include "diagrams/canvas.h"

#include <cmath>
#include <numeric>

namespace lc
{
namespace
{

using Point = D2D1_POINT_2F;
using step::Vector;

constexpr float kBond = 26; // how long a usual one is, in points
constexpr float kLetter = 12.5f;
constexpr uint32_t kInk = 0xff22242a;

class FormulaWriter
{
public:
    explicit FormulaWriter(const Molecule& molecule) : m_molecule(molecule), m_bonds(molecule.atoms.size())
    {
        double length = 0;
        for (const Bond& bond : molecule.bonds)
        {
            length += Length(PlaceOf(bond.second) - PlaceOf(bond.first));
            m_bonds[bond.first].push_back(&bond);
            m_bonds[bond.second].push_back(&bond);
        }
        length = molecule.bonds.empty() ? 1.4 : length / static_cast<double>(molecule.bonds.size());
        m_scale = length > 1e-6 ? kBond / length : 1;
    }

    std::unique_ptr<PictureReader> Write()
    {
        std::ranges::for_each(m_molecule.bonds, [&](const Bond& bond) { DrawBond(bond); });
        for (size_t i = 0; i < m_molecule.atoms.size(); ++i)
        {
            if (HasLetters(i))
            {
                DrawLetters(i);
            }
            else if (m_bonds[i].empty())
            {
                DrawLetters(i); // Otherwise, nobody would see it.
            }
        }
        return m_canvas.Finish();
    }

private:
    const Vector& PlaceOf(size_t atom) const noexcept { return m_molecule.atoms[atom].place; }

    Point ToPoint(size_t atom) const noexcept
    {
        const Vector& place = PlaceOf(atom);
        return {static_cast<float>(place.x * m_scale), static_cast<float>(-place.y * m_scale)};
    }

    bool HasLetters(size_t atom) const noexcept
    {
        const Atom& each = m_molecule.atoms[atom];
        return each.element != "C" || each.charge != 0 || m_bonds[atom].empty();
    }

    // --- Lines ------------------------------------------------------------------------------------------------------

    void DrawBond(const Bond& bond)
    {
        Point from = ToPoint(bond.first);
        Point to = ToPoint(bond.second);
        const float length = std::hypot(to.x - from.x, to.y - from.y);
        if (length < 1)
        {
            return;
        }
        const Point way = {(to.x - from.x) / length, (to.y - from.y) / length};
        const Point side = {-way.y, way.x};
        // Letters have space around them.
        constexpr float kSpace = 8.5f;
        const float before = HasLetters(bond.first) ? std::min(kSpace, 0.35f * length) : 0;
        const float after = HasLetters(bond.second) ? std::min(kSpace, 0.35f * length) : 0;
        from = {from.x + way.x * before, from.y + way.y * before};
        to = {to.x - way.x * after, to.y - way.y * after};
        const Pen pen{.color = kInk, .width = 1.5f, .isRound = true};
        const auto draw = [&](float moved, float shorter, Pen::Dashes dashes = Pen::Dashes::None) {
            Pen own = pen;
            own.dashes = dashes;
            const Point begin = {from.x + side.x * moved + way.x * (before > 0 ? 0 : shorter),
                                 from.y + side.y * moved + way.y * (before > 0 ? 0 : shorter)};
            const Point end = {to.x + side.x * moved - way.x * (after > 0 ? 0 : shorter),
                               to.y + side.y * moved - way.y * (after > 0 ? 0 : shorter)};
            m_canvas.AddConnection({.places = {begin, end}, .pen = own});
        };
        if (bond.depth != 0)
        {
            DrawWedge(from, to, side, bond.depth > 0);
            return;
        }
        constexpr float kApart = 4;
        if (bond.order == 2 || bond.order == 4)
        {
            // The second line is on the side where more of the molecule is, or both are beside the middle.
            const float more = SideOf(bond, side);
            if (more == 0 && bond.order == 2)
            {
                draw(kApart / 2, 0);
                draw(-kApart / 2, 0);
                return;
            }
            draw(0, 0);
            draw(more < 0 ? -kApart : kApart, 3.5f, bond.order == 4 ? Pen::Dashes::Dashes : Pen::Dashes::None);
            return;
        }
        draw(0, 0);
        if (bond.order == 3)
        {
            draw(kApart, 3);
            draw(-kApart, 3);
        }
    }

    // Above 0 if more is on this side of the bond, and 0 if nothing else is there
    float SideOf(const Bond& bond, Point side) const
    {
        float sum = 0;
        for (const size_t end : {bond.first, bond.second})
        {
            const Point here = ToPoint(end);
            for (const Bond* const other : m_bonds[end])
            {
                if (other != &bond)
                {
                    const Point there = ToPoint(other->first == end ? other->second : other->first);
                    const float away = (there.x - here.x) * side.x + (there.y - here.y) * side.y;
                    sum += away > 1 ? 1.0f : away < -1 ? -1.0f : 0.0f;
                }
            }
        }
        return m_bonds[bond.first].size() > 1 && m_bonds[bond.second].size() > 1 ? sum : 0;
    }

    // It gets wider towards the second atom. One that goes into the paper consists of short lines.
    void DrawWedge(Point from, Point to, Point side, bool isFilled)
    {
        constexpr float kHalf = 3.2f;
        if (isFilled)
        {
            Outline wedge;
            wedge.MoveTo(from.x, from.y);
            wedge.LineTo(to.x + side.x * kHalf, to.y + side.y * kHalf);
            wedge.LineTo(to.x - side.x * kHalf, to.y - side.y * kHalf);
            wedge.Close();
            m_canvas.AddOutline(std::move(wedge), {.color = kInk}, {}, D2D1::Matrix3x2F::Identity());
            return;
        }
        constexpr int kLines = 6;
        for (int i = 1; i <= kLines; ++i)
        {
            const float share = static_cast<float>(i) / kLines;
            const Point middle = {from.x + (to.x - from.x) * share, from.y + (to.y - from.y) * share};
            const float half = kHalf * share;
            m_canvas.AddConnection({.places = {{middle.x - side.x * half, middle.y - side.y * half},
                                               {middle.x + side.x * half, middle.y + side.y * half}},
                                    .pen = {.color = kInk, .width = 1.1f}});
        }
    }

    // --- Letters ----------------------------------------------------------------------------------------------------

    // Hydrogen that is not drawn, but has to be there
    int HiddenHydrogen(size_t atom) const
    {
        const Atom& each = m_molecule.atoms[atom];
        const std::string& sign = each.element;
        const int usual = sign == "N" || sign == "P"                                   ? 3
                          : sign == "O" || sign == "S" || sign == "Se"                 ? 2
                          : sign == "C"                                                ? 4
                          : sign == "F" || sign == "Cl" || sign == "Br" || sign == "I" ? 1
                          : sign == "B"                                                ? 3
                                                                                       : 0;
        double used = 0;
        for (const Bond* const bond : m_bonds[atom])
        {
            used += bond->order == 4 ? 1.5 : bond->order;
        }
        const int bonds = static_cast<int>(used + 0.01);
        const int charged = sign == "C" ? -std::abs(each.charge) : sign == "B" ? -each.charge : each.charge;
        const int more = usual + charged - bonds;
        // Sulfur and phosphorus can have more bonds than usual.
        return usual == 0 || (bonds > usual && charged == 0) ? 0 : std::clamp(more, 0, 4);
    }

    static uint32_t InkOf(const std::string& sign) noexcept
    {
        if (sign == "C" || sign == "H")
        {
            return kInk;
        }
        const Model::Color& color = FindElement(sign).color;
        // Bright ones would be hard to read on paper.
        const float light = 0.3f * color[0] + 0.59f * color[1] + 0.11f * color[2];
        const float share = light > 120 ? 120 / light : 1;
        const auto part = [&](size_t index) { return static_cast<uint32_t>(static_cast<float>(color[index]) * share); };
        return 0xff000000 | part(0) << 16 | part(1) << 8 | part(2);
    }

    void DrawLetters(size_t atom)
    {
        const Atom& each = m_molecule.atoms[atom];
        const Point place = ToPoint(atom);
        Letters letters = {.font = L"Arial", .size = kLetter, .color = InkOf(each.element)};
        // The hydrogen is on the side where there is no bond.
        float right = 0;
        for (const Bond* const bond : m_bonds[atom])
        {
            right += ToPoint(bond->first == atom ? bond->second : bond->first).x - place.x;
        }
        const bool isAtLeft = right > 2;
        const int hydrogen = HiddenHydrogen(atom);
        const std::wstring sign(each.element.begin(), each.element.end());
        std::vector<Piece> middle = {{.text = sign, .letters = letters}};
        std::vector<Piece> beside;
        Letters low = letters;
        low.smaller = 0.7f;
        low.raised = -0.2f;
        Letters high = letters;
        high.smaller = 0.7f;
        high.raised = 0.35f;
        if (hydrogen > 0)
        {
            beside.push_back({.text = L"H", .letters = letters});
            if (hydrogen > 1)
            {
                beside.push_back({.text = std::to_wstring(hydrogen), .letters = low});
            }
        }
        if (each.charge != 0)
        {
            const int size = std::abs(each.charge);
            const std::wstring charge = (size > 1 ? std::to_wstring(size) : L"") + (each.charge > 0 ? L"+" : L"\x2212");
            (hydrogen > 0 && !isAtLeft ? beside : middle).push_back({.text = charge, .letters = high});
        }
        const float half = m_canvas.Letters().WidthOf(sign, letters) / 2;
        const Frame around = {place.x - half, place.y - kLetter / 2, place.x + half, place.y + kLetter / 2};
        const auto add = [&](const std::vector<Piece>& pieces, const Frame& frame, Side side) {
            if (!pieces.empty())
            {
                m_canvas.AddText(
                    [=](float) {
                        std::vector<Block> blocks;
                        blocks.emplace_back().paragraph = Paragraph{.pieces = pieces, .end = letters};
                        return blocks;
                    },
                    {.frame = frame, .across = side, .isWrapped = false});
            }
        };
        add(middle, around, Side::Left);
        add(beside,
            isAtLeft ? Frame{around.left - 60, around.top, around.left + 1, around.bottom}
                     : Frame{around.right - 1, around.top, around.right + 60, around.bottom},
            isAtLeft ? Side::Right : Side::Left);
    }

    const Molecule& m_molecule;
    std::vector<std::vector<const Bond*>> m_bonds; // of every atom
    double m_scale = 1;
    Canvas m_canvas;
};

} // namespace

std::unique_ptr<PictureReader> DrawFormula(const Molecule& molecule)
{
    return FormulaWriter(molecule).Write();
}

} // namespace lc
