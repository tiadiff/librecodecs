#pragma once

// ICC profiles, which describe what the numbers of a picture look like. Little CMS understands them.

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace lc
{

struct CloseProfile
{
    void operator()(void* profile) const noexcept;
};
using ProfilePtr = std::unique_ptr<void, CloseProfile>;

// Returns null when it is not valid.
ProfilePtr OpenProfile(std::span<const uint8_t> data) noexcept;

// Whether a profile is for red, green and blue, and not for shades of grey or inks.
bool IsRgbProfile(std::span<const uint8_t> data) noexcept;

// The colours that cameras offer besides the ordinary ones. Empty when that fails.
std::vector<uint8_t> MakeAdobeRgbProfile();

} // namespace lc
