#pragma once

// Draws what somebody has made with EAGLE since its sixth version: circuits (.sch) and the boards for them (.brd).

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsEagleFile(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenEagleFile(const std::vector<uint8_t>& file);

} // namespace lc
