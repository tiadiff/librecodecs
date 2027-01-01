#pragma once

// Reads molecules: those that chemists draw (.mol, .sdf, .mol2, .xyz), those of life (.pdb, .cif) and those in crystals
// (.cif).

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsMolecule(std::span<const uint8_t> beginning) noexcept;
// Only the first one, if there are several. Throws when it is damaged.
std::unique_ptr<PictureReader> OpenMolecule(const std::vector<uint8_t>& file);

} // namespace lc
