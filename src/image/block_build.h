#pragma once

// Shows what somebody has built in Minecraft and saved for others: with Litematica (.litematic), with WorldEdit
// (.schem, .schematic), or with the game itself (.nbt, .mcstructure).

#include "image/model_file.h"

namespace lc
{

bool IsBlockBuild(std::span<const uint8_t> beginning);

// Throws when it is damaged, too large, or empty.
Model ReadBlockBuild(std::span<const uint8_t> file);

} // namespace lc
