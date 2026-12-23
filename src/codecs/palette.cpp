#include "pch.h"

#include "codecs/palette.h"

namespace lc
{
namespace
{

constexpr size_t kColors = AVPALETTE_COUNT;
constexpr uint32_t kOpaque = 0xff000000;

// What the pixels mean in a QuickTime file that does not say so: the colours of a Macintosh.
Palette MacintoshColors(int bits)
{
    switch (bits)
    {
    case 1:
        return {0xffffff, 0x000000};
    case 2:
        return {0xffffff, 0xacacac, 0x555555, 0x000000};
    case 4:
        return {0xffffff, 0xfcf305, 0xff6402, 0xdd0806, 0xf20884, 0x4600a5, 0x0000d4, 0x02abea,
                0x1fb714, 0x006411, 0x562c05, 0x90713a, 0xc0c0c0, 0x808080, 0x404040, 0x000000};
    default:
        break;
    }
    // A cube of 6 x 6 x 6 colours without black, more shades of red, green, blue and grey, and black.
    Palette palette;
    constexpr uint32_t kSteps[] = {0xff, 0xcc, 0x99, 0x66, 0x33, 0x00};
    for (const uint32_t red : kSteps)
    {
        for (const uint32_t green : kSteps)
        {
            for (const uint32_t blue : kSteps)
            {
                palette.push_back(red << 16 | green << 8 | blue);
            }
        }
    }
    palette.pop_back();
    for (const uint32_t shades : {0x010000u, 0x000100u, 0x000001u, 0x010101u})
    {
        for (const uint32_t level : {0xeeu, 0xddu, 0xbbu, 0xaau, 0x88u, 0x77u, 0x55u, 0x44u, 0x22u, 0x11u})
        {
            palette.push_back(level * shades);
        }
    }
    palette.push_back(0);
    return palette;
}

Palette ShadesOfGrey(int bits)
{
    const uint32_t count = 1u << bits;
    Palette palette;
    for (uint32_t i = 0; i < count; ++i)
    {
        palette.push_back((255 - i * 255 / (count - 1)) * 0x010101);
    }
    return palette;
}

uint32_t ReadBigEndian16(std::span<const uint8_t> data, size_t position) noexcept
{
    return position + 2 <= data.size() ? uint32_t{data[position]} << 8 | data[position + 1] : 0;
}

// Entries of four numbers with 16 bits each, of which the upper half counts: unused, red, green, blue.
Palette ReadColorTable(std::span<const uint8_t> table)
{
    const uint32_t first = ReadBigEndian16(table, 0) << 16 | ReadBigEndian16(table, 2);
    const uint32_t last = ReadBigEndian16(table, 6);
    Palette palette(kColors);
    size_t position = 8;
    for (uint32_t i = first; i <= last && i < kColors && position + 8 <= table.size(); ++i, position += 8)
    {
        palette[i] = uint32_t{table[position + 2]} << 16 | uint32_t{table[position + 4]} << 8 | table[position + 6];
    }
    return palette;
}

Palette Complete(Palette palette)
{
    palette.resize(kColors);
    for (uint32_t& color : palette)
    {
        color |= kOpaque;
    }
    return palette;
}

} // namespace

Palette ReadAviPalette(std::span<const uint8_t> entries)
{
    if (entries.empty())
    {
        return {};
    }
    Palette palette(kColors);
    memcpy(palette.data(), entries.data(), std::min(entries.size(), kColors * sizeof(uint32_t)));
    return Complete(std::move(palette));
}

QuickTimeColors ReadQuickTimeColors(std::span<const uint8_t> sampleEntry, AVCodecID codec)
{
    constexpr size_t kDepth = 82;
    constexpr size_t kTableId = 84;
    constexpr size_t kTable = 86;
    if (sampleEntry.size() < kTable)
    {
        return {};
    }
    QuickTimeColors colors{.depth = static_cast<int>(ReadBigEndian16(sampleEntry, kDepth))};
    const int bits = colors.depth & 0x1f;
    const bool isGrey = (colors.depth & 0x20) != 0;
    if ((bits != 1 && bits != 2 && bits != 4 && bits != 8) || (isGrey && codec == AV_CODEC_ID_CINEPAK))
    {
        return colors; // there is no palette
    }
    const bool hasTable = ReadBigEndian16(sampleEntry, kTableId) == 0;
    colors.depth = bits;
    colors.palette = Complete(hasTable             ? ReadColorTable(sampleEntry.subspan(kTable))
                              : isGrey && bits > 1 ? ShadesOfGrey(bits)
                                                   : MacintoshColors(bits));
    return colors;
}

} // namespace lc
