#pragma once

// What tables of Excel have in common if they are no texts: those from before 2007 (.xls), and those of today that open
// faster (.xlsb).

#include "office/sheet.h"

namespace lc
{

// Of 32 bits: a whole number or the more important half of another one, and maybe a hundredth of it
double FromShortNumber(uint32_t packed) noexcept;
const wchar_t* NameOfError(uint8_t error) noexcept;

// Styles have numbers. A pattern with two colours looks like one between them.
uint32_t MakePaper(uint32_t pattern, uint32_t ink, uint32_t paper) noexcept;
Pen MakeEdge(uint32_t style, uint32_t color) noexcept;
CellLook::Across ToAcross(int number) noexcept;
CellLook::Down ToDown(int number) noexcept;
// 1 to 90 degrees go up, and 91 to 180 down. With 255, the letters are below each other.
float ToTurn(int number) noexcept;

// A text, and from which letter on it has another font
struct LongText
{
    std::wstring letters;
    std::vector<std::pair<uint16_t, uint16_t>> fonts;
};
SheetCell MakeTextCell(const LongText& text, size_t look, const std::function<Letters(int font)>& lettersOf);

} // namespace lc
