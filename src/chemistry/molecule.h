#pragma once

// Molecules, and what they look like: small ones have balls for atoms and sticks between them, and of the long chains
// of life only the way of the chain is seen. All lengths are ångströms, and an atom of hydrogen is about one wide.

#include "image/model_file.h"
#include "image/step_geometry.h"

#include <optional>
#include <string>

namespace lc
{

struct Atom
{
    step::Vector place;
    std::string element; // its sign, such as "Cl"
    int charge = 0;
};

struct Bond
{
    size_t first = 0;
    size_t second = 0;
    int order = 1; // 4 if all of a ring are the same
    int depth = 0; // 1 if it comes out of the paper, and -1 if it goes into it. Only in drawings.
};

// A part of a long chain
struct Link
{
    enum class Fold : uint8_t
    {
        Loose,
        Helix,
        Strand,
    };
    std::string chain;
    int number = 0;
    step::Vector middle;                // of the atom that all of them have
    std::optional<step::Vector> across; // where something else is attached to it
    bool isNucleic = false;             // It belongs to DNA or something like that.
    std::optional<step::Vector> sugar;  // Then there is a base between these two.
    std::optional<step::Vector> base;
    char letter = 0; // of the base
    Fold fold = Fold::Loose;
};

struct Molecule
{
    std::vector<Atom> atoms;
    std::vector<Bond> bonds;
    std::vector<Link> links;
    // The edges of a crystal, which is the same again next to each of them
    std::vector<std::array<step::Vector, 2>> edges;
};

struct Element
{
    std::string_view sign;
    Model::Color color;
    float radius = 1.5f; // of what is in the middle of a bond
};
// Something pink if nobody knows it
const Element& FindElement(std::string_view sign) noexcept;

// For files that only say where the atoms are
void FindBonds(Molecule& molecule);

// Its widest side is turned to the viewer. Throws when there is nothing to see.
Model MakeModel(const Molecule& molecule);

} // namespace lc
