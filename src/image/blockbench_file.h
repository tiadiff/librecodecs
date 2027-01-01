#pragma once

// Reads models of Blockbench (.bbmodel), with which people make animals, tools and furniture for Minecraft. They
// consist of boxes with small pictures on their sides.

#include "image/model_file.h"

namespace lc
{

bool IsBlockbench(std::string_view beginning) noexcept;
Model ReadBlockbench(std::string_view text);

} // namespace lc
