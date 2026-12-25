#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lc
{

// Files name a language with three letters, as in "ita". Programs that look for the one a person prefers expect the
// two letters of RFC 1766, as in "it". Where these do not exist, the three remain. Empty when it is unknown.
std::wstring LanguageTag(std::wstring_view code);

// Those the user of this computer understands, best first.
std::vector<std::wstring> PreferredLanguages();

struct TrackInfo
{
    std::wstring language; // RFC 1766
    std::wstring title;
    std::wstring note; // what distinguishes it from others in the same language, if it has no title
};

// How tracks are called where somebody can choose one, in the language of the computer. Those of which nothing is known
// have no name.
std::vector<std::wstring> NamesOf(std::span<const TrackInfo> tracks);

} // namespace lc
