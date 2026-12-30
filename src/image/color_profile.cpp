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

std::vector<uint8_t> MakeAdobeRgbProfile()
{
    constexpr cmsCIExyY kWhite{0.3127, 0.3290, 1};
    constexpr cmsCIExyYTRIPLE kPrimaries{{0.64, 0.33, 1}, {0.21, 0.71, 1}, {0.15, 0.06, 1}};
    constexpr double kGamma = 563.0 / 256;
    constexpr double kVersion = 2.1; // Everybody understands this one.
    cmsToneCurve* curve = cmsBuildGamma(nullptr, kGamma);
    cmsToneCurve* const curves[] = {curve, curve, curve};
    const ProfilePtr profile(curve ? cmsCreateRGBProfile(&kWhite, &kPrimaries, curves) : nullptr);
    cmsFreeToneCurve(curve);
    uint32_t size = 0;
    if (!profile)
    {
        return {};
    }
    cmsSetProfileVersion(profile.get(), kVersion);
    if (!cmsSaveProfileToMem(profile.get(), nullptr, &size))
    {
        return {};
    }
    std::vector<uint8_t> data(size);
    return cmsSaveProfileToMem(profile.get(), data.data(), &size) ? data : std::vector<uint8_t>{};
}

} // namespace lc
