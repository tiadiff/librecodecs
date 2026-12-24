#pragma once

#include <string>
#include <string_view>

namespace lc
{

// Files name a language with three letters, as in "ita". Programs that look for the one a person prefers expect the
// two letters of RFC 1766, as in "it". Where these do not exist, the three remain. Empty when it is unknown.
std::wstring LanguageTag(std::wstring_view code);

} // namespace lc
