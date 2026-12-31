#pragma once

// Shows people and dates: the cards that phones and programs for mail give to each other (.vcf), and what calendars
// exchange, such as invitations and tickets (.ics). Both are written in the same way.

#include "image/picture_reader.h"

#include <span>
#include <vector>

namespace lc
{

bool IsCard(std::span<const uint8_t> beginning) noexcept;
// Of one of them, everything important is seen, and of several a list. Throws when there is nothing in it.
std::unique_ptr<PictureReader> OpenCard(const std::vector<uint8_t>& file);

} // namespace lc
