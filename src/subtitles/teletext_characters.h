#pragma once

// The characters of teletext, from chapter 15 of EN 300 706.

namespace lc
{

// Alphabets are numbered as in table 32 there: eight belong to every region, and the header of a page says which of
// them it uses. The region is in packets of its own, or nowhere. Then this guesses it from the language, and returns
// the number of its first alphabet.
int FirstAlphabet(std::wstring_view language) noexcept;

// Nothing is known here about the Arabic and the Hebrew ones, which are written from right to left.
bool IsKnownAlphabet(int alphabet) noexcept;

// A character that is part of a page, with a code from 0x20 to 0x7f.
wchar_t PageCharacter(int alphabet, uint8_t code) noexcept;

// One that is added to a page: a letter with one of 15 accents, where 0 is none, or something else.
std::wstring AccentedCharacter(int alphabet, uint8_t code, int accent);
wchar_t SpecialCharacter(int alphabet, uint8_t code) noexcept;

} // namespace lc
