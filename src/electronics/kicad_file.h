#pragma once

// Draws what somebody has made with KiCad: circuits (.kicad_sch) and the boards for them (.kicad_pcb).

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsKicadFile(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenKicadFile(const std::vector<uint8_t>& file);

} // namespace lc
