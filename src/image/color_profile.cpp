#include "pch.h"

#include "image/color_profile.h"

#include <lcms2.h>

namespace lc
{

void CloseProfile::operator()(void* profile) const noexcept
{
    cmsCloseProfile(profile);
}

ProfilePtr OpenProfile(std::span<const uint8_t> data) noexcept
{
    return ProfilePtr(data.empty() ? nullptr : cmsOpenProfileFromMem(data.data(), static_cast<uint32_t>(data.size())));
}

bool IsRgbProfile(std::span<const uint8_t> data) noexcept
{
    constexpr size_t kHeaderSize = 128;
    constexpr size_t kColors = 16;
    return data.size() > kHeaderSize && memcmp(data.data() + kColors, "RGB ", 4) == 0;
}

} // namespace lc
