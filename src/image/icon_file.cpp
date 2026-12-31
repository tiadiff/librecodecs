#include "pch.h"

#include "image/icon_file.h"
#include "image/collage.h"
#include "image/open_picture.h"

#include <map>

extern "C"
{
#include <libavutil/intreadwrite.h>
}
#include <wincodec.h>

namespace lc
{
namespace
{

using namespace std::string_view_literals;
using Bytes = std::span<const uint8_t>;

void Require(bool isRight)
{
    THROW_HR_IF(WINCODEC_ERR_BADIMAGE, !isRight);
}

std::string_view ToText(Bytes data) noexcept
{
    return {reinterpret_cast<const char*>(data.data()), data.size()};
}

std::unique_ptr<PictureReader> Show(const Picture& picture)
{
    auto collage = std::make_unique<Collage>(picture.width, picture.height);
    collage->Add(picture, {});
    return collage;
}

// The colours come one after the other, and what repeats is only written once.
std::vector<uint8_t> UnpackColors(Bytes packed, size_t size)
{
    std::vector<uint8_t> colors;
    for (size_t place = 0; place < packed.size() && colors.size() < size;)
    {
        const size_t control = packed[place++];
        if (control < 0x80)
        {
            const size_t count = std::min(control + 1, packed.size() - place);
            colors.insert(colors.end(), packed.begin() + static_cast<ptrdiff_t>(place),
                          packed.begin() + static_cast<ptrdiff_t>(place + count));
            place += count;
        }
        else if (place < packed.size())
        {
            colors.insert(colors.end(), control - 0x80 + 3, packed[place++]);
        }
    }
    colors.resize(size);
    return colors;
}

} // namespace

bool IsMacIcon(Bytes beginning) noexcept
{
    return beginning.size() > 16 && ToText(beginning).starts_with("icns"sv);
}

// There is one for every size. The new ones are pictures, and the old ones only pixels with the opacity somewhere else.
std::unique_ptr<PictureReader> OpenMacIcon(Bytes file)
{
    std::map<std::string_view, Bytes> parts;
    for (size_t place = 8; place + 8 <= file.size();)
    {
        const size_t length = AV_RB32(&file[place + 4]);
        Require(length >= 8 && length <= file.size() - place);
        parts[ToText(file.subspan(place, 4))] = file.subspan(place + 8, length - 8);
        place += length;
    }
    for (const std::string_view name :
         {"ic10"sv, "ic09"sv, "ic14"sv, "ic08"sv, "ic13"sv, "ic07"sv, "ic12"sv, "icp6"sv, "ic11"sv, "icp5"sv, "icp4"sv})
    {
        const auto found = parts.find(name);
        const bool isPicture =
            found != parts.end() &&
            (ToText(found->second).starts_with("\x89PNG"sv) ||
             ToText(found->second.subspan(std::min<size_t>(found->second.size(), 4))).starts_with("jP"sv) ||
             ToText(found->second).starts_with("\xff\x4f\xff\x51"sv));
        if (isPicture)
        {
            return OpenPicture(found->second);
        }
    }
    struct Size
    {
        std::string_view colors;
        std::string_view opacity;
        int width = 0;
        size_t before = 0; // the colours
    };
    for (const Size& size :
         {Size{"it32", "t8mk", 128, 4}, Size{"ih32", "h8mk", 48}, Size{"il32", "l8mk", 32}, Size{"is32", "s8mk", 16}})
    {
        const auto colors = parts.find(size.colors);
        const auto opacity = parts.find(size.opacity);
        const size_t count = size_t{1} * size.width * size.width;
        if (colors == parts.end() || colors->second.size() < size.before)
        {
            continue;
        }
        const std::vector<uint8_t> all = UnpackColors(colors->second.subspan(size.before), 3 * count);
        const bool isSheer = opacity != parts.end() && opacity->second.size() >= count;
        Picture picture{.width = size.width, .height = size.width, .hasAlpha = isSheer};
        picture.pixels.resize(4 * count);
        for (size_t i = 0; i < count; ++i)
        {
            for (size_t channel = 0; channel < 3; ++channel)
            {
                picture.pixels[4 * i + channel] = all[(2 - channel) * count + i];
            }
            picture.pixels[4 * i + 3] = isSheer ? opacity->second[i] : uint8_t{255};
        }
        return Show(picture);
    }
    THROW_HR(WINCODEC_ERR_BADIMAGE);
}

uint32_t FindGameIcon(Bytes beginning) noexcept
{
    // The logo of the maker is in all of them, and its checksum is always the same.
    constexpr size_t kHeader = 0x160;
    constexpr uint16_t kChecksum = 0xcf56;
    return beginning.size() >= kHeader && AV_RL16(&beginning[0x15c]) == kChecksum ? AV_RL32(&beginning[0x68]) : 0;
}

namespace
{

constexpr std::string_view kPspGame = "\0PBP"sv;
constexpr std::string_view k3dsProgram = "3DSX"sv;
constexpr std::string_view k3dsGame = "\x20\x20\0\0"sv; // how long the first part is
constexpr std::string_view kSwitchProgram = "NRO0"sv;
constexpr size_t kPlaceOfSwitch = 16;

// 48 by 48 pixels in squares with a side of 8. In each, the bits of a number say in turns where it is across and down.
std::unique_ptr<PictureReader> Open3dsIcon(Bytes about)
{
    constexpr size_t kIcon = 0x24c0;
    constexpr int kWidth = 48;
    constexpr int kLarger = 4;
    Require(ToText(about).starts_with("SMDH"sv) && about.size() >= kIcon + size_t{2} * kWidth * kWidth);
    Picture picture{.width = kWidth * kLarger, .height = kWidth * kLarger};
    picture.pixels.resize(size_t{4} * picture.width * picture.height, 255);
    for (int i = 0; i < picture.width * picture.height; ++i)
    {
        const int x = i % picture.width / kLarger;
        const int y = i / picture.width / kLarger;
        int place = (y / 8 * (kWidth / 8) + x / 8) * 64;
        for (int bit = 0; bit < 3; ++bit)
        {
            place += (x >> bit & 1) << (2 * bit) | (y >> bit & 1) << (2 * bit + 1);
        }
        const int color = AV_RL16(&about[kIcon + static_cast<size_t>(2 * place)]);
        uint8_t* const pixel = &picture.pixels[size_t{4} * i];
        pixel[0] = static_cast<uint8_t>((color & 31) * 255 / 31);
        pixel[1] = static_cast<uint8_t>((color >> 5 & 63) * 255 / 63);
        pixel[2] = static_cast<uint8_t>((color >> 11) * 255 / 31);
    }
    return Show(picture);
}

} // namespace

bool IsConsoleGame(Bytes beginning) noexcept
{
    const std::string_view text = ToText(beginning);
    return text.starts_with(kPspGame) || text.starts_with(k3dsProgram) || text.starts_with(k3dsGame) ||
           text.substr(std::min(kPlaceOfSwitch, text.size())).starts_with(kSwitchProgram);
}

std::unique_ptr<PictureReader> OpenConsoleGame(AVIOContext* file)
{
    constexpr size_t kLongest = 0x40;
    constexpr int64_t kLargest = 16 * 1024 * 1024;
    const std::vector<uint8_t> head = ReadPart(file, 0, kLongest);
    Require(head.size() == kLongest);
    const auto numberAt = [&](size_t place) { return AV_RL32(&head[place]); };
    const std::string_view text = ToText(head);
    if (text.starts_with(kPspGame))
    {
        // The places of all parts, of which the second one is the icon
        const uint32_t begin = numberAt(12);
        const uint32_t end = numberAt(16);
        Require(end > begin);
        return OpenPicture(ReadPart(file, begin, std::min<int64_t>(end - begin, kLargest)));
    }
    if (text.starts_with(k3dsProgram))
    {
        return Open3dsIcon(ReadPart(file, numberAt(0x20), numberAt(0x24)));
    }
    if (text.starts_with(k3dsGame))
    {
        // What it is about comes last, behind five parts that begin at multiples of 64. The sizes are not in this
        // order.
        constexpr int64_t kAround = 64;
        constexpr int64_t kBeforeIcon = 0x400;
        int64_t place = 0;
        for (const size_t size : {0x00, 0x08, 0x0c, 0x10, 0x18}) // the head, signatures, a ticket, a list, the content
        {
            place += (int64_t{numberAt(size)} + kAround - 1) / kAround * kAround;
        }
        return Open3dsIcon(ReadPart(file, place + kBeforeIcon, numberAt(0x14)));
    }
    // Behind the program, there is a list with the place and the length of the icon.
    const int64_t behind = numberAt(kPlaceOfSwitch + 8);
    const std::vector<uint8_t> list = ReadPart(file, behind, 24);
    Require(list.size() == 24 && ToText(list).starts_with("ASET"sv));
    return OpenPicture(ReadPart(file, behind + AV_RL32(&list[8]), std::min<int64_t>(AV_RL32(&list[16]), kLargest)));
}

// Sixteen squares with 8 by 8 pixels, and 16 colours, of which the first one is none
std::unique_ptr<PictureReader> OpenGameIcon(Bytes icon)
{
    constexpr int kWidth = 32;
    constexpr int kLarger = 8; // so that the pixels stay sharp
    Require(icon.size() >= kGameIconSize);
    Picture picture{.width = kWidth * kLarger, .height = kWidth * kLarger, .hasAlpha = true};
    picture.pixels.resize(size_t{4} * picture.width * picture.height);
    for (int i = 0; i < picture.width * picture.height; ++i)
    {
        const int x = i % picture.width / kLarger;
        const int y = i / picture.width / kLarger;
        const size_t place = 0x20 + static_cast<size_t>((y / 8 * 4 + x / 8) * 32 + y % 8 * 4 + x % 8 / 2);
        const int index = x % 2 == 0 ? icon[place] & 15 : icon[place] >> 4;
        const int color = AV_RL16(&icon[0x220 + static_cast<size_t>(2 * index)]);
        for (int channel = 0; channel < 3; ++channel)
        {
            const int value = color >> (10 - 5 * channel) & 31;
            picture.pixels[size_t{4} * i + channel] = static_cast<uint8_t>(value << 3 | value >> 2);
        }
        picture.pixels[size_t{4} * i + 3] = index == 0 ? uint8_t{0} : uint8_t{255};
    }
    return Show(picture);
}

} // namespace lc
