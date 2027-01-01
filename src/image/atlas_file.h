#pragma once

// Draws maps that only consist of borders, roads and places: those for websites (.geojson, .topojson), and shapefiles
// (.shp), which most authorities have.

#include "image/picture_reader.h"

#include <span>

namespace lc
{

bool IsAtlas(std::span<const uint8_t> beginning) noexcept;
// Throws when it is damaged, or when there is nothing in it.
std::unique_ptr<PictureReader> OpenAtlas(std::span<const uint8_t> file);

} // namespace lc
