#include "pch.h"

#include "image/color_profile.h"

#include <lcms2.h>
#include <wincodec.h>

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

void ConvertToSrgb(Picture& picture, std::span<const uint8_t> profile)
{
    const auto factory = wil::CoCreateInstance<IWICImagingFactory>(CLSID_WICImagingFactory);
    wil::com_ptr<IWICColorContext> source;
    THROW_IF_FAILED(factory->CreateColorContext(&source));
    THROW_IF_FAILED(source->InitializeFromMemory(profile.data(), static_cast<UINT>(profile.size())));
    wil::com_ptr<IWICColorContext> target;
    THROW_IF_FAILED(factory->CreateColorContext(&target));
    constexpr UINT kSrgb = 1;
    THROW_IF_FAILED(target->InitializeFromExifColorSpace(kSrgb));

    const GUID& format = picture.hasAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat32bppBGR;
    const UINT stride = 4 * static_cast<UINT>(picture.width);
    const auto size = static_cast<UINT>(picture.pixels.size());
    wil::com_ptr<IWICBitmap> bitmap; // a copy, so that the result can go to where the picture is now
    THROW_IF_FAILED(factory->CreateBitmapFromMemory(static_cast<UINT>(picture.width), static_cast<UINT>(picture.height),
                                                    format, stride, size, picture.pixels.data(), &bitmap));
    wil::com_ptr<IWICColorTransform> transform;
    THROW_IF_FAILED(factory->CreateColorTransformer(&transform));
    THROW_IF_FAILED(transform->Initialize(bitmap.get(), source.get(), target.get(), format));
    THROW_IF_FAILED(transform->CopyPixels(nullptr, stride, size, picture.pixels.data()));
}

} // namespace lc
