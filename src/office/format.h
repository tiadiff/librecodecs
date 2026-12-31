#pragma once

// How a paragraph and its letters look after all styles, whichever kind of document it is.

#include "office/flow.h"

namespace lc
{

class Xml;

// Letters without a colour of their own are black, or white if the paper is dark.
constexpr uint32_t kAutomatic = 0;
bool IsDark(uint32_t color) noexcept;

// So much of an ink on a paper looks like a colour in between. Without a colour, they are black and white.
uint32_t MixInk(uint32_t ink, uint32_t paper, float share) noexcept;

enum class Numbering : uint8_t
{
    Decimal,
    WithZero, // in front of the first nine
    UpperRoman,
    LowerRoman,
    UpperLetter,
    LowerLetter,
    None,
};
std::wstring WriteListNumber(int number, Numbering numbering);

struct Format
{
    Paragraph paragraph;
    Letters letters;
    uint32_t paper = 0;
    Sides<Pen> edges;
    Sides<float> distances{};
    bool isCloseToSame = false;
    bool beginsPage = false;
    bool isHidden = false;
    std::string list; // the number of the list to which it belongs
    int level = 0;
    const Xml* frame = nullptr; // if it has a place of its own
};

} // namespace lc
