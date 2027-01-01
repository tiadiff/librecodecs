#pragma once

// Shows the textures of some games that have formats of their own: those by Valve (.vtf), Blizzard (.blp) and Bohemia
// (.paa).

#include "image/picture_reader.h"

namespace lc
{

bool IsGameTexture(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenGameTexture(const std::vector<uint8_t>& file);

} // namespace lc
