#pragma once

// Pictures that Windows has recorded as a list of what it has drawn (.wmf, .emf). Office likes them.

#include "image/picture.h"

namespace lc
{

bool IsMetafile(std::span<const uint8_t> file) noexcept;

// The longer side gets this length. The paper is white, or transparent where nothing is drawn.
Picture DrawMetafile(std::span<const uint8_t> file, int size);

} // namespace lc
