#pragma once

// How letters of every country are written in letters and business cards, so that they survived their way when all
// computers only knew those of America.

#include <string>
#include <string_view>

namespace lc
{

// Of a name such as "iso-8859-1". If nobody knows it, that of UTF-8.
UINT CodePageOf(std::string_view name);
std::wstring FromCodePage(std::string_view text, UINT page);

// "=3D" is a sign that would not have been safe, and "=" at the end of a line says that it goes on. In a single word, a
// space is written differently.
std::string FromQuotedPrintable(std::string_view text, bool isWord = false);

// "%20" is a space, as in addresses of websites.
std::string FromPercent(std::string_view text);

} // namespace lc
