#pragma once

// Reads scenes of iPhones and iPads (.usdz), which people get when they scan something or look at furniture in their
// room, and the formats of Pixar that are in them (.usdc, .usda).

#include "image/model_file.h"

namespace lc
{

class ZipFile;

bool IsUsd(std::span<const uint8_t> beginning) noexcept;
bool HasUsd(const ZipFile& archive) noexcept;

// Throws when there is nothing to see.
Model ReadUsd(std::span<const uint8_t> file);
Model ReadUsd(const ZipFile& archive);

} // namespace lc
