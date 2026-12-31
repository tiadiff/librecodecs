#include "pch.h"

#include "office/metafile.h"

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

using unique_metafile = wil::unique_any<HENHMETAFILE, decltype(&DeleteEnhMetaFile), DeleteEnhMetaFile>;

constexpr uint32_t kPlaceable = 0x9ac6cdd7; // the old ones, with a header that says how large they are
constexpr size_t kPlaceableHeader = 22;

bool IsNew(std::span<const uint8_t> file) noexcept
{
    constexpr uint32_t kMark = 0x464d4520; // " EMF"
    return file.size() > 88 && AV_RL32(file.data()) == 1 && AV_RL32(&file[40]) == kMark;
}

bool IsOld(std::span<const uint8_t> file) noexcept
{
    // Whether it is on a disc or in memory, how long the header is, and the version of Windows
    return file.size() > 18 && (AV_RL16(file.data()) == 1 || AV_RL16(file.data()) == 2) && AV_RL16(&file[2]) == 9 &&
           (AV_RL16(&file[4]) == 0x300 || AV_RL16(&file[4]) == 0x100);
}

unique_metafile Open(std::span<const uint8_t> file)
{
    if (IsNew(file))
    {
        return unique_metafile(SetEnhMetaFileBits(static_cast<UINT>(file.size()), file.data()));
    }
    METAFILEPICT size{.mm = MM_ANISOTROPIC};
    if (AV_RL32(file.data()) == kPlaceable)
    {
        const int units = std::max<int>(AV_RL16(&file[14]), 1);
        const auto toHundredths = [&](int first, int last) {
            return std::max(1, std::abs(last - first) * 2540 / units);
        };
        size.xExt = toHundredths(static_cast<int16_t>(AV_RL16(&file[6])), static_cast<int16_t>(AV_RL16(&file[10])));
        size.yExt = toHundredths(static_cast<int16_t>(AV_RL16(&file[8])), static_cast<int16_t>(AV_RL16(&file[12])));
        file = file.subspan(kPlaceableHeader);
    }
    return unique_metafile(
        SetWinMetaFileBits(static_cast<UINT>(file.size()), file.data(), nullptr, size.xExt > 0 ? &size : nullptr));
}

} // namespace

bool IsMetafile(std::span<const uint8_t> file) noexcept
{
    return IsNew(file) || IsOld(file) || (file.size() > kPlaceableHeader + 18 && AV_RL32(file.data()) == kPlaceable);
}

Picture DrawMetafile(std::span<const uint8_t> file, int size)
{
    const unique_metafile drawing = Open(file);
    THROW_HR_IF_NULL(WINCODEC_ERR_BADIMAGE, drawing.get());
    ENHMETAHEADER header{};
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, GetEnhMetaFileHeader(drawing.get(), sizeof(header), &header) == 0);
    const auto wide = static_cast<double>(header.rclFrame.right) - header.rclFrame.left;
    const auto high = static_cast<double>(header.rclFrame.bottom) - header.rclFrame.top;
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !(wide > 0 && high > 0));
    const double scale = size / std::max(wide, high);
    Picture picture{.width = std::max(1, static_cast<int>(wide * scale)),
                    .height = std::max(1, static_cast<int>(high * scale)),
                    .hasAlpha = true};

    // It says nothing about opacity. What looks the same on white and on black paper is there, and everything else is
    // not.
    const BITMAPINFO format{.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER),
                                          .biWidth = picture.width,
                                          .biHeight = -picture.height,
                                          .biPlanes = 1,
                                          .biBitCount = 32}};
    const wil::unique_hdc canvas(CreateCompatibleDC(nullptr));
    THROW_LAST_ERROR_IF_NULL(canvas);
    std::array<std::vector<uint8_t>, 2> looks;
    const size_t bytes = size_t{4} * picture.width * picture.height;
    for (const int paper : {255, 0})
    {
        void* pixels = nullptr;
        const wil::unique_hbitmap bitmap(CreateDIBSection(canvas.get(), &format, DIB_RGB_COLORS, &pixels, nullptr, 0));
        THROW_LAST_ERROR_IF_NULL(bitmap);
        memset(pixels, paper, bytes);
        const auto before = wil::SelectObject(canvas.get(), bitmap.get());
        const RECT whole = {0, 0, picture.width, picture.height};
        PlayEnhMetaFile(canvas.get(), drawing.get(), &whole); // Most of it is there even if something goes wrong.
        GdiFlush();
        const auto* const first = static_cast<const uint8_t*>(pixels);
        looks[paper == 0 ? 1 : 0].assign(first, first + bytes);
    }
    picture.pixels = std::move(looks[0]);
    for (size_t i = 0; i < bytes; i += 4)
    {
        const int opacity = 255 - std::max(picture.pixels[i + 1] - looks[1][i + 1], 0);
        for (size_t channel = 0; channel < 3; ++channel)
        {
            // The one on black paper is the colour multiplied by the opacity.
            picture.pixels[i + channel] =
                static_cast<uint8_t>(opacity > 0 ? std::min(looks[1][i + channel] * 255 / opacity, 255) : 0);
        }
        picture.pixels[i + 3] = static_cast<uint8_t>(opacity);
    }
    return picture;
}

} // namespace lc
