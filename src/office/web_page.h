#pragma once

// Turns what was written for a browser into paragraphs and tables. Most letters in a mailbox are written like that. A
// browser can do much more, but they only use what every program for mail understands.

#include "office/flow.h"

namespace lc
{

struct WebPage
{
    std::string_view text; // in UTF-8
    float width = 0;       // how much space there is, in points
    // One of the pictures that have come along with it, by its address. Null if it is somewhere else.
    std::function<std::shared_ptr<const Picture>(std::string_view address)> find;
};

// Damaged ones end somewhere. Nothing if there is nothing to see.
std::vector<Block> ReadWebPage(const WebPage& page);

// "#ff0000", "red" and "rgb(255, 0, 0)" are the same. 0 if it is none, or if nobody can see it.
uint32_t ColorFromCss(std::string_view text) noexcept;

// Signs with a name, such as "&eacute;", and those with a number
std::wstring FromHtml(std::string_view text);

} // namespace lc
