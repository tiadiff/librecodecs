#include "pch.h"

#include "image/exif.h"

namespace lc
{
namespace
{

// Finds the beginning of the TIFF header. A number in front of it should tell where that is, but not all do.
std::span<uint8_t> FindTiff(std::span<uint8_t> exif) noexcept
{
    constexpr std::string_view kBeginnings[] = {std::string_view("II*\0", 4), std::string_view("MM\0*", 4)};
    constexpr size_t kLongestPrefix = 64;
    for (size_t place = 0; place + 8 <= exif.size() && place < kLongestPrefix; ++place)
    {
        const std::string_view text(reinterpret_cast<const char*>(exif.data()) + place, 4);
        if (std::ranges::find(kBeginnings, text) != std::end(kBeginnings))
        {
            return exif.subspan(place);
        }
    }
    return {};
}

void ForgetOrientation(std::span<uint8_t> tiff) noexcept
{
    const bool isLittleEndian = tiff[0] == 'I';
    const auto number = [&](size_t place, size_t size) {
        uint32_t value = 0;
        for (size_t i = 0; i < size; ++i)
        {
            value |= uint32_t{tiff[place + i]} << 8 * (isLittleEndian ? i : size - 1 - i);
        }
        return value;
    };
    constexpr uint32_t kOrientation = 0x0112;
    constexpr size_t kEntrySize = 12;
    const size_t directory = number(4, 4);
    if (directory > tiff.size() - 2)
    {
        return;
    }
    const size_t count = number(directory, 2);
    for (size_t entry = directory + 2; entry < directory + 2 + count * kEntrySize; entry += kEntrySize)
    {
        if (entry + kEntrySize > tiff.size())
        {
            return;
        }
        if (number(entry, 2) == kOrientation)
        {
            tiff[entry + 8] = isLittleEndian ? 1 : 0;
            tiff[entry + 9] = isLittleEndian ? 0 : 1;
        }
    }
}

} // namespace

std::vector<uint8_t> CleanExif(std::vector<uint8_t> data)
{
    const std::span<uint8_t> tiff = FindTiff(data);
    if (tiff.empty())
    {
        return {};
    }
    ForgetOrientation(tiff);
    return {tiff.begin(), tiff.end()};
}

} // namespace lc
