#pragma once

// Draws small molecules as chemists do it on paper: atoms of carbon are only corners, and the others are letters.

#include "chemistry/molecule.h"
#include "image/picture_reader.h"

namespace lc
{

// It has to be flat, with nothing in the third direction.
std::unique_ptr<PictureReader> DrawFormula(const Molecule& molecule);

} // namespace lc
