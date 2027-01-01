#include "pch.h"

#include "office/biff.h"
#include "office/format.h"

namespace lc
{

double FromShortNumber(uint32_t packed) noexcept
{
    double number = 0;
    if ((packed & 2) != 0)
    {
        number = static_cast<int32_t>(packed) >> 2;
    }
    else
    {
        const uint64_t bits = uint64_t{packed & 0xfffffffc} << 32;
        memcpy(&number, &bits, sizeof(number));
    }
    return (packed & 1) != 0 ? number / 100 : number;
}

const wchar_t* NameOfError(uint8_t error) noexcept
{
    switch (error)
    {
    case 0x00:
        return L"#NULL!";
    case 0x07:
        return L"#DIV/0!";
    case 0x0f:
        return L"#VALUE!";
    case 0x17:
        return L"#REF!";
    case 0x1d:
        return L"#NAME?";
    case 0x24:
        return L"#NUM!";
    default:
        return L"#N/A";
    }
}

uint32_t MakePaper(uint32_t pattern, uint32_t ink, uint32_t paper) noexcept
{
    constexpr std::array<float, 19> kShares = {0,    1,    0.5f, 0.75f, 0.25f, 0.4f, 0.4f, 0.4f,   0.4f,   0.5f,
                                               0.6f, 0.3f, 0.3f, 0.3f,  0.3f,  0.4f, 0.4f, 0.125f, 0.0625f};
    return pattern == 0               ? 0
           : pattern == 1             ? ink
           : pattern < kShares.size() ? MixInk(ink, paper, kShares[pattern])
                                      : paper;
}

Pen MakeEdge(uint32_t style, uint32_t color) noexcept
{
    if (style == 0)
    {
        return {};
    }
    const bool isThick = style == 5 || style == 6;
    const bool isMedium = style == 2 || style == 8 || style == 10 || style == 12 || style == 13;
    const bool isBroken = style == 3 || style >= 8;
    return {.color = color,
            .width = isThick      ? 2.0f
                     : isMedium   ? 1.5f
                     : style == 7 ? 0.4f
                                  : 0.75f,
            .dashes = isBroken     ? Pen::Dashes::Dashes
                      : style == 4 ? Pen::Dashes::Dots
                                   : Pen::Dashes::None};
}

CellLook::Across ToAcross(int number) noexcept
{
    return number == 0                  ? CellLook::Across::Usual
           : number == 2 || number == 6 ? CellLook::Across::Middle
           : number == 3                ? CellLook::Across::Right
                                        : CellLook::Across::Left;
}

CellLook::Down ToDown(int number) noexcept
{
    return number == 0 ? CellLook::Down::Top : number == 2 ? CellLook::Down::Bottom : CellLook::Down::Middle;
}

float ToTurn(int number) noexcept
{
    return static_cast<float>(number <= 90 ? -number : number <= 180 ? number - 90 : 0);
}

SheetCell MakeTextCell(const LongText& text, size_t look, const std::function<Letters(int font)>& lettersOf)
{
    SheetCell cell{.kind = text.letters.empty() ? SheetCell::Kind::Nothing : SheetCell::Kind::Text, .look = look};
    size_t begin = 0;
    std::optional<Letters> letters;
    for (const auto& [place, font] : text.fonts)
    {
        const size_t end = std::clamp<size_t>(place, begin, text.letters.size());
        cell.parts.push_back({text.letters.substr(begin, end - begin), letters});
        begin = end;
        letters = lettersOf(font);
    }
    cell.parts.push_back({text.letters.substr(begin), letters});
    std::erase_if(cell.parts, [](const SheetCell::Part& part) { return part.text.empty(); });
    return cell;
}

} // namespace lc
