#pragma once

// What pages have in common that nobody has designed, such as letters, invoices and dates: their letters, how people
// are shown, and how dates are written.

#include "office/flow.h"

namespace lc
{

constexpr uint32_t kInk = 0xff202020;
constexpr uint32_t kPaleInk = 0xff6e6e6e;

// A line, or a paragraph if it is longer. Somebody may have written a whole book into it, so it has an end.
Block MakeLine(std::wstring text, float size, uint32_t color = kInk, bool isBold = false, Side side = Side::Left,
               size_t most = 400);
// A list with nothing else in it
std::vector<Block> MakeList(Block block);

// A photo in a circle, or the first letters of the name
void DrawPerson(PrintedPage& page, Typesetter& typesetter, const Frame& frame, const std::wstring& name,
                const std::shared_ptr<const Picture>& photo = nullptr);

// As this computer writes them. Empty if it is none.
std::wstring WriteDay(const SYSTEMTIME& date);
std::wstring WriteTime(const SYSTEMTIME& date);

} // namespace lc
