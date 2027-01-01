#pragma once

// Draws what somebody has sketched in Excalidraw (.excalidraw). There, lines look as if they were drawn by hand, but in
// a small picture nobody would see that.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsWhiteboard(std::span<const uint8_t> beginning) noexcept;
std::unique_ptr<PictureReader> OpenWhiteboard(const std::vector<uint8_t>& file);

} // namespace lc
